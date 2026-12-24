/*
 * apk.c -- reads the game's files straight out of the user's APK.
 *
 * The game stores every asset uncompressed (that is what the fake ".mp3"
 * suffix is for), and reads them through a file descriptor plus offset, so
 * nothing has to be unpacked.  Only the native library is deflated; a small
 * inflater below handles that one file at boot.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>

#include "shim.h"

typedef struct {
	char *name;
	uint32_t local_offset;
	uint32_t data_offset; /* resolved lazily, 0 = unknown */
	uint32_t csize, usize;
	uint16_t method;
} apk_entry;

static char apk_path[256];
static apk_entry *entries;
static int num_entries;

static uint16_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

static int entry_cmp(const void *a, const void *b) {
	return strcmp(((const apk_entry *)a)->name, ((const apk_entry *)b)->name);
}

int apk_fd(void) {
	return open(apk_path, O_RDONLY);
}

static int read_at(int fd, uint32_t off, void *buf, size_t len) {
	if (lseek(fd, off, SEEK_SET) < 0)
		return -1;
	uint8_t *p = buf;
	while (len) {
		int n = read(fd, p, len);
		if (n <= 0)
			return -1;
		p += n;
		len -= n;
	}
	return 0;
}

int apk_open(const char *path) {
	/* forget the previous archive, if any */
	for (int n = 0; n < num_entries; n++)
		free(entries[n].name);
	free(entries);
	entries = NULL;
	num_entries = 0;

	snprintf(apk_path, sizeof(apk_path), "%s", path);
	int fd = apk_fd();
	if (fd < 0)
		return -1;

	long size = lseek(fd, 0, SEEK_END);
	uint32_t tail = size < 0x10016 ? size : 0x10016;
	uint8_t *buf = malloc(tail);
	int ret = -1;
	uint8_t *cd = NULL;

	if (!buf || read_at(fd, size - tail, buf, tail) < 0)
		goto out;

	int i;
	for (i = tail - 22; i >= 0; i--)
		if (rd32(buf + i) == 0x06054b50)
			break;
	if (i < 0)
		goto out;

	int count = rd16(buf + i + 10);
	uint32_t cd_size = rd32(buf + i + 12);
	uint32_t cd_off = rd32(buf + i + 16);

	cd = malloc(cd_size);
	if (!cd || read_at(fd, cd_off, cd, cd_size) < 0)
		goto out;

	entries = calloc(count, sizeof(*entries));
	uint8_t *p = cd;
	for (int n = 0; n < count && p + 46 <= cd + cd_size; n++) {
		if (rd32(p) != 0x02014b50)
			break;
		int nlen = rd16(p + 28), elen = rd16(p + 30), clen = rd16(p + 32);
		apk_entry *e = &entries[num_entries++];
		e->method = rd16(p + 10);
		e->csize = rd32(p + 20);
		e->usize = rd32(p + 24);
		e->local_offset = rd32(p + 42);
		e->name = malloc(nlen + 1);
		memcpy(e->name, p + 46, nlen);
		e->name[nlen] = 0;
		p += 46 + nlen + elen + clen;
	}
	qsort(entries, num_entries, sizeof(*entries), entry_cmp);
	ret = 0;
out:
	free(cd);
	free(buf);
	close(fd);
	return ret;
}

static apk_entry *lookup(const char *name) {
	apk_entry key = { .name = (char *)name };
	apk_entry *e = bsearch(&key, entries, num_entries, sizeof(*entries), entry_cmp);
	if (e && !e->data_offset) {
		uint8_t hdr[30];
		int fd = apk_fd();
		if (fd < 0)
			return NULL;
		int ok = read_at(fd, e->local_offset, hdr, sizeof(hdr)) == 0 && rd32(hdr) == 0x04034b50;
		close(fd);
		if (!ok)
			return NULL;
		e->data_offset = e->local_offset + 30 + rd16(hdr + 26) + rd16(hdr + 28);
	}
	return e;
}

const char *apk_entry_name(int index, uint32_t *length) {
	if (index < 0 || index >= num_entries)
		return NULL;
	if (length)
		*length = entries[index].usize;
	return entries[index].name;
}

int apk_find(const char *name, uint32_t *offset, uint32_t *length) {
	apk_entry *e = lookup(name);
	if (!e || e->method != 0)
		return -1;
	*offset = e->data_offset;
	*length = e->usize;
	return 0;
}

/* ---- inflate (RFC 1951), enough for one .so at startup ------------------ */

typedef struct {
	const uint8_t *in;
	uint32_t in_len, in_pos;
	uint8_t *out;
	uint32_t out_len, out_pos;
	uint32_t bitbuf;
	int bitcnt;
	int err;
} inf_state;

typedef struct {
	uint16_t count[16];
	uint16_t symbol[288];
} huff;

static int inf_bits(inf_state *s, int need) {
	uint32_t v = s->bitbuf;
	while (s->bitcnt < need) {
		if (s->in_pos >= s->in_len) {
			s->err = 1;
			return 0;
		}
		v |= (uint32_t)s->in[s->in_pos++] << s->bitcnt;
		s->bitcnt += 8;
	}
	s->bitbuf = v >> need;
	s->bitcnt -= need;
	return v & ((1u << need) - 1);
}

static void huff_build(huff *h, const uint8_t *lengths, int n) {
	uint16_t offs[16];
	memset(h->count, 0, sizeof(h->count));
	for (int i = 0; i < n; i++)
		h->count[lengths[i]]++;
	h->count[0] = 0;
	offs[1] = 0;
	for (int i = 1; i < 15; i++)
		offs[i + 1] = offs[i] + h->count[i];
	for (int i = 0; i < n; i++)
		if (lengths[i])
			h->symbol[offs[lengths[i]]++] = i;
}

static int huff_decode(inf_state *s, const huff *h) {
	int code = 0, first = 0, index = 0;
	for (int len = 1; len <= 15; len++) {
		code |= inf_bits(s, 1);
		int count = h->count[len];
		if (code - count < first)
			return h->symbol[index + (code - first)];
		index += count;
		first += count;
		first <<= 1;
		code <<= 1;
		if (s->err)
			break;
	}
	s->err = 1;
	return 0;
}

static void inf_block(inf_state *s, const huff *lit, const huff *dist) {
	static const uint16_t lbase[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
	static const uint8_t lext[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
	static const uint16_t dbase[30] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
	static const uint8_t dext[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

	while (!s->err) {
		int sym = huff_decode(s, lit);
		if (sym < 256) {
			if (s->out_pos >= s->out_len) {
				s->err = 1;
				return;
			}
			s->out[s->out_pos++] = sym;
		} else if (sym == 256) {
			return;
		} else {
			sym -= 257;
			if (sym >= 29) {
				s->err = 1;
				return;
			}
			uint32_t len = lbase[sym] + inf_bits(s, lext[sym]);
			int ds = huff_decode(s, dist);
			if (ds >= 30) {
				s->err = 1;
				return;
			}
			uint32_t d = dbase[ds] + inf_bits(s, dext[ds]);
			if (d > s->out_pos || s->out_pos + len > s->out_len) {
				s->err = 1;
				return;
			}
			for (; len; len--, s->out_pos++)
				s->out[s->out_pos] = s->out[s->out_pos - d];
		}
	}
}

static int inflate_raw(const uint8_t *in, uint32_t in_len, uint8_t *out, uint32_t out_len) {
	static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
	inf_state s = { .in = in, .in_len = in_len, .out = out, .out_len = out_len };
	huff *lit = malloc(sizeof(huff)), *dist = malloc(sizeof(huff));
	uint8_t lengths[320];
	int last;

	do {
		last = inf_bits(&s, 1);
		int type = inf_bits(&s, 2);
		if (type == 0) {
			s.bitbuf = 0;
			s.bitcnt = 0;
			if (s.in_pos + 4 > s.in_len) {
				s.err = 1;
				break;
			}
			uint32_t len = rd16(s.in + s.in_pos);
			s.in_pos += 4;
			if (s.in_pos + len > s.in_len || s.out_pos + len > s.out_len) {
				s.err = 1;
				break;
			}
			memcpy(s.out + s.out_pos, s.in + s.in_pos, len);
			s.in_pos += len;
			s.out_pos += len;
		} else if (type == 1) {
			int i = 0;
			for (; i < 144; i++) lengths[i] = 8;
			for (; i < 256; i++) lengths[i] = 9;
			for (; i < 280; i++) lengths[i] = 7;
			for (; i < 288; i++) lengths[i] = 8;
			huff_build(lit, lengths, 288);
			for (i = 0; i < 30; i++) lengths[i] = 5;
			huff_build(dist, lengths, 30);
			inf_block(&s, lit, dist);
		} else if (type == 2) {
			int nlen = inf_bits(&s, 5) + 257;
			int ndist = inf_bits(&s, 5) + 1;
			int ncode = inf_bits(&s, 4) + 4;
			memset(lengths, 0, 19);
			for (int i = 0; i < ncode; i++)
				lengths[order[i]] = inf_bits(&s, 3);
			huff_build(lit, lengths, 19);
			int i = 0;
			while (i < nlen + ndist && !s.err) {
				int sym = huff_decode(&s, lit);
				if (sym < 16) {
					lengths[i++] = sym;
				} else {
					int prev = 0, rep;
					if (sym == 16) {
						if (i == 0) {
							s.err = 1;
							break;
						}
						prev = lengths[i - 1];
						rep = 3 + inf_bits(&s, 2);
					} else if (sym == 17) {
						rep = 3 + inf_bits(&s, 3);
					} else {
						rep = 11 + inf_bits(&s, 7);
					}
					if (i + rep > nlen + ndist) {
						s.err = 1;
						break;
					}
					while (rep--)
						lengths[i++] = prev;
				}
			}
			if (!s.err) {
				huff_build(lit, lengths, nlen);
				huff_build(dist, lengths + nlen, ndist);
				inf_block(&s, lit, dist);
			}
		} else {
			s.err = 1;
		}
	} while (!last && !s.err);

	free(lit);
	free(dist);
	return (s.err || s.out_pos != out_len) ? -1 : 0;
}

void *apk_read(const char *name, uint32_t *length) {
	apk_entry *e = lookup(name);
	if (!e || (e->method != 0 && e->method != 8))
		return NULL;

	int fd = apk_fd();
	if (fd < 0)
		return NULL;
	uint8_t *raw = malloc(e->csize ? e->csize : 1);
	int ok = raw && read_at(fd, e->data_offset, raw, e->csize) == 0;
	close(fd);
	if (!ok) {
		free(raw);
		return NULL;
	}
	if (e->method == 0) {
		*length = e->usize;
		return raw;
	}

	uint8_t *out = malloc(e->usize ? e->usize : 1);
	if (!out || inflate_raw(raw, e->csize, out, e->usize) < 0) {
		free(raw);
		free(out);
		return NULL;
	}
	free(raw);
	*length = e->usize;
	return out;
}
