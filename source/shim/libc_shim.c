/*
 * libc_shim.c -- the parts of bionic's C library whose data layouts differ
 * from the libc we are linked against.  Everything that shares a layout is
 * passed straight through from dynlib.c.
 */
#include <stdio.h>
#include <stdlib.h>
#include <malloc.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/time.h>

#include "shim.h"
#include "libc_shim.h"

/* ---- stdio --------------------------------------------------------------
 * The game was compiled against bionic's inline getc()/putc(), which poke at
 * FILE fields directly.  It gets FILE objects with bionic's layout whose
 * buffer counters are pinned at zero, so every inline access falls through
 * to __srget/__swbuf, which forward to the real stream.
 */
typedef struct {
	unsigned char *_p;
	int _r;
	int _w;
	short _flags;
	short _file;
	uint8_t rest[84 - 16];
	FILE *real;
	/* Descriptor-backed read stream (fdopen); see below. */
	int fd;
	uint8_t *buf;
	int buf_pos, buf_len;
	long pos; /* file offset of buf[0] */
	int unget;
	int eof, err;
} bfile;

#define BIONIC_SF_SIZE 84
uint8_t bionic_sF[BIONIC_SF_SIZE * 3];
/* newer games import the three streams as pointers instead */
void *bionic_stdin = &bionic_sF[0], *bionic_stdout = &bionic_sF[BIONIC_SF_SIZE], *bionic_stderr = &bionic_sF[BIONIC_SF_SIZE * 2];

static int is_std(void *f) {
	uintptr_t p = (uintptr_t)f, base = (uintptr_t)bionic_sF;
	return p >= base && p < base + sizeof(bionic_sF);
}

static FILE *R(void *f) {
	if (is_std(f)) {
		switch (((uintptr_t)f - (uintptr_t)bionic_sF) / BIONIC_SF_SIZE) {
		case 0: return stdin;
		case 1: return stdout;
		default: return stderr;
		}
	}
	return ((bfile *)f)->real;
}

/* Is this one of the descriptor-backed streams? */
static bfile *D(void *f) {
	if (is_std(f))
		return NULL;
	bfile *b = f;
	return b->real ? NULL : b;
}

static void *wrap(FILE *real) {
	if (!real)
		return NULL;
	bfile *b = calloc(1, sizeof(*b));
	b->real = real;
	b->fd = -1;
	b->_file = fileno(real);
	return b;
}

void *fopen_shim(const char *path, const char *mode) { return wrap(fopen(path, mode)); }
void *tmpfile_shim(void) { return NULL; }

/*
 * The game reads every asset as fdopen(dup(apk descriptor)).  Rather than
 * lean on the local libc's fdopen/dup/fcntl agreeing with bionic's, these
 * streams are a small read buffer over the descriptor.
 */
#define DBUF_SIZE 16384

void *fdopen_shim(int fd, const char *mode) {
	(void)mode;
	if (fd < 0)
		return NULL;
	bfile *b = calloc(1, sizeof(*b));
	b->fd = fd;
	b->_file = fd;
	b->buf = malloc(DBUF_SIZE);
	b->unget = -1;
	b->pos = lseek(fd, 0, SEEK_CUR);
	if (b->pos < 0)
		b->pos = 0;
	return b;
}

static size_t d_read(bfile *b, void *ptr, size_t want) {
	uint8_t *out = ptr;
	size_t got = 0;

	if (want && b->unget >= 0) {
		*out++ = b->unget;
		b->unget = -1;
		got++;
	}
	while (got < want) {
		int avail = b->buf_len - b->buf_pos;
		if (avail > 0) {
			size_t n = want - got < (size_t)avail ? want - got : (size_t)avail;
			memcpy(out, b->buf + b->buf_pos, n);
			b->buf_pos += n;
			out += n;
			got += n;
			continue;
		}
		b->pos += b->buf_len;
		b->buf_pos = b->buf_len = 0;
		if (want - got >= DBUF_SIZE) {
			/* Large reads go straight to the caller's buffer. */
			int n = read(b->fd, out, want - got);
			if (n <= 0) {
				if (n < 0) b->err = 1; else b->eof = 1;
				break;
			}
			b->pos += n;
			out += n;
			got += n;
		} else {
			int n = read(b->fd, b->buf, DBUF_SIZE);
			if (n <= 0) {
				if (n < 0) b->err = 1; else b->eof = 1;
				break;
			}
			b->buf_len = n;
		}
	}
	return got;
}

static long d_tell(bfile *b) { return b->pos + b->buf_pos - (b->unget >= 0 ? 1 : 0); }

static int d_seek(bfile *b, long off, int whence) {
	if (whence == SEEK_CUR) {
		off += d_tell(b);
		whence = SEEK_SET;
	}
	b->unget = -1;
	b->eof = 0;
	if (whence == SEEK_SET && off >= b->pos && off <= b->pos + b->buf_len) {
		b->buf_pos = off - b->pos;
		return 0;
	}
	long r = lseek(b->fd, off, whence);
	if (r < 0)
		return -1;
	b->pos = r;
	b->buf_pos = b->buf_len = 0;
	return 0;
}

static int d_getc(bfile *b) {
	uint8_t c;
	return d_read(b, &c, 1) == 1 ? c : EOF;
}

void *freopen_shim(const char *path, const char *mode, void *f) {
	if (D(f))
		return NULL;
	FILE *real = freopen(path, mode, R(f));
	if (!real)
		return NULL;
	if (!is_std(f))
		((bfile *)f)->real = real;
	return f;
}

int fclose_shim(void *f) {
	if (is_std(f))
		return 0;
	bfile *b = f;
	int r;
	if (b->real) {
		r = fclose(b->real);
	} else {
		r = close(b->fd);
		free(b->buf);
	}
	free(b);
	return r;
}

size_t fread_shim(void *ptr, size_t size, size_t n, void *f) {
	bfile *b = D(f);
	if (!b)
		return fread(ptr, size, n, R(f));
	if (!size || !n)
		return 0;
	return d_read(b, ptr, size * n) / size;
}

int fseek_shim(void *f, long off, int whence) {
	bfile *b = D(f);
	return b ? d_seek(b, off, whence) : fseek(R(f), off, whence);
}

long ftell_shim(void *f) {
	bfile *b = D(f);
	return b ? d_tell(b) : ftell(R(f));
}

int fflush_shim(void *f) {
	if (!f)
		return fflush(NULL);
	return D(f) ? 0 : fflush(R(f));
}

int ferror_shim(void *f) {
	bfile *b = D(f);
	return b ? b->err : ferror(R(f));
}

static int is_console(FILE *f);

int feof_shim(void *f) {
	bfile *b = D(f);
	return b ? b->eof : feof(R(f));
}

void clearerr_shim(void *f) {
	bfile *b = D(f);
	if (b)
		b->eof = b->err = 0;
	else
		clearerr(R(f));
}

int vfprintf_shim(void *f, const char *fmt, va_list va) {
	if (D(f))
		return -1;
	FILE *r = R(f);
	if (is_console(r)) {
		char buf[1024];
		int n = vsnprintf(buf, sizeof(buf), fmt, va);
		plat_log("%s", buf);
		return n;
	}
	return vfprintf(r, fmt, va);
}

char *fgets_shim(char *s, int n, void *f) {
	bfile *b = D(f);
	if (!b)
		return fgets(s, n, R(f));
	int i = 0;
	while (i < n - 1) {
		int c = d_getc(b);
		if (c == EOF)
			break;
		s[i++] = c;
		if (c == '\n')
			break;
	}
	if (i == 0)
		return NULL;
	s[i] = 0;
	return s;
}

int getc_shim(void *f) {
	bfile *b = D(f);
	return b ? d_getc(b) : fgetc(R(f));
}

int ungetc_shim(int c, void *f) {
	bfile *b = D(f);
	if (!b)
		return ungetc(c, R(f));
	if (c == EOF || b->unget >= 0)
		return EOF;
	b->unget = (unsigned char)c;
	b->eof = 0;
	return c;
}

int setvbuf_shim(void *f, char *buf, int mode, size_t size) { (void)f; (void)buf; (void)mode; (void)size; return 0; }

int fgetpos_shim(void *f, long *pos) {
	long p = ftell_shim(f);
	if (p < 0)
		return -1;
	*pos = p;
	return 0;
}
int fsetpos_shim(void *f, const long *pos) { return fseek_shim(f, *pos, SEEK_SET); }

static int is_console(FILE *f) { return f == stdout || f == stderr; }

size_t fwrite_shim(const void *ptr, size_t size, size_t n, void *f) {
	if (D(f))
		return 0;
	FILE *r = R(f);
	if (is_console(r)) {
		plat_log("%.*s", (int)(size * n), (const char *)ptr);
		return n;
	}
	return fwrite(ptr, size, n, r);
}

int fputs_shim(const char *s, void *f) {
	if (D(f))
		return EOF;
	FILE *r = R(f);
	if (is_console(r)) {
		plat_log("%s", s);
		return 0;
	}
	return fputs(s, r);
}

int fputc_shim(int c, void *f) {
	if (D(f))
		return EOF;
	FILE *r = R(f);
	if (is_console(r)) {
		plat_log("%c", c);
		return c;
	}
	return fputc(c, r);
}

int fprintf_shim(void *f, const char *fmt, ...) {
	if (D(f))
		return -1;
	FILE *r = R(f);
	va_list va;
	int n;
	va_start(va, fmt);
	if (is_console(r)) {
		char buf[1024];
		n = vsnprintf(buf, sizeof(buf), fmt, va);
		plat_log("%s", buf);
	} else {
		n = vfprintf(r, fmt, va);
	}
	va_end(va);
	return n;
}

int fscanf_shim(void *f, const char *fmt, ...) {
	if (D(f))
		return EOF;
	va_list va;
	va_start(va, fmt);
	int n = vfscanf(R(f), fmt, va);
	va_end(va);
	return n;
}

int printf_shim(const char *fmt, ...) {
	char buf[1024];
	va_list va;
	va_start(va, fmt);
	int n = vsnprintf(buf, sizeof(buf), fmt, va);
	va_end(va);
	plat_log("%s", buf);
	return n;
}

int vprintf_shim(const char *fmt, va_list va) {
	char buf[1024];
	int n = vsnprintf(buf, sizeof(buf), fmt, va);
	plat_log("%s", buf);
	return n;
}

int puts_shim(const char *s) {
	plat_log("%s\n", s);
	return 0;
}

int putchar_shim(int c) {
	plat_log("%c", c);
	return c;
}

/* Reached from the game's inlined getc()/putc(), which have just
 * decremented the (always zero) buffer counter. */
int srget_shim(void *f) {
	((bfile *)f)->_r = 0;
	return getc_shim(f);
}

int swbuf_shim(int c, void *f) {
	((bfile *)f)->_w = 0;
	return fputc_shim(c, f);
}

char *tmpnam_shim(char *s) { (void)s; return NULL; }

/* ---- file descriptors --------------------------------------------------- */

int open_shim(const char *path, int flags, ...) {
	int native = flags & 3; /* O_RDONLY/O_WRONLY/O_RDWR agree everywhere */
	if (flags & 0100) native |= O_CREAT;
	if (flags & 0200) native |= O_EXCL;
	if (flags & 01000) native |= O_TRUNC;
	if (flags & 02000) native |= O_APPEND;
	return open(path, native, 0666);
}

/* Linux/ARM struct stat (the 64-bit one bionic uses) */
typedef struct {
	uint64_t st_dev;
	uint8_t pad0[4];
	uint32_t st_ino32;
	uint32_t st_mode;
	uint32_t st_nlink;
	uint32_t st_uid, st_gid;
	uint64_t st_rdev;
	uint8_t pad3[4];
	int64_t st_size;
	uint32_t st_blksize;
	uint64_t st_blocks;
	uint32_t st_atime_, st_atime_nsec;
	uint32_t st_mtime_, st_mtime_nsec;
	uint32_t st_ctime_, st_ctime_nsec;
	uint64_t st_ino;
} bionic_stat;

static void conv_stat(const struct stat *st, bionic_stat *out) {
	memset(out, 0, sizeof(*out));
	out->st_mode = st->st_mode;
	out->st_nlink = 1;
	out->st_size = st->st_size;
	out->st_blksize = 4096;
	out->st_blocks = (st->st_size + 511) / 512;
	out->st_atime_ = st->st_atime;
	out->st_mtime_ = st->st_mtime;
	out->st_ctime_ = st->st_ctime;
}

int fstat_shim(int fd, bionic_stat *out) {
	struct stat st;
	int r = fstat(fd, &st);
	if (r == 0)
		conv_stat(&st, out);
	return r;
}

int lstat_shim(const char *path, bionic_stat *out) {
	struct stat st;
	int r = stat(path, &st);
	if (r == 0)
		conv_stat(&st, out);
	return r;
}

int mkdir_shim(const char *path, unsigned mode) {
	(void)mode;
	return mkdir(path, 0777);
}

ssize_t pread_shim(int fd, void *buf, size_t n, long off) {
	if (lseek(fd, off, SEEK_SET) < 0)
		return -1;
	return read(fd, buf, n);
}

ssize_t pwrite_shim(int fd, const void *buf, size_t n, long off) {
	if (lseek(fd, off, SEEK_SET) < 0)
		return -1;
	return write(fd, buf, n);
}

ssize_t write_shim(int fd, const void *buf, size_t n) {
	if (fd == 1 || fd == 2) {
		plat_log("%.*s", (int)n, (const char *)buf);
		return n;
	}
	return write(fd, buf, n);
}

/* The game dup()s asset descriptors and closes the original straight away.
 * Opening the same file again gives it what it wants without relying on
 * descriptor duplication in the local libc. */
int dup_shim(int fd) {
	long pos = lseek(fd, 0, SEEK_CUR);
	int nfd = apk_fd();
	if (nfd < 0)
		return -1;
	if (pos > 0)
		lseek(nfd, pos, SEEK_SET);
	return nfd;
}

int fcntl_shim(int fd, int cmd, ...) { (void)fd; (void)cmd; return 0; }

/* bionic's struct dirent */
typedef struct {
	uint64_t d_ino;
	int64_t d_off;
	uint16_t d_reclen;
	uint8_t d_type;
	char d_name[256];
} bionic_dirent;

typedef struct {
	DIR *dir;
	bionic_dirent ent;
} dir_shim;

void *opendir_shim(const char *path) {
	DIR *d = opendir(path);
	if (!d)
		return NULL;
	dir_shim *s = calloc(1, sizeof(*s));
	s->dir = d;
	return s;
}

void *readdir_shim(dir_shim *s) {
	struct dirent *e = readdir(s->dir);
	if (!e)
		return NULL;
	memset(&s->ent, 0, sizeof(s->ent));
	s->ent.d_reclen = sizeof(s->ent);
	s->ent.d_type = 0; /* DT_UNKNOWN: callers fall back to stat */
	snprintf(s->ent.d_name, sizeof(s->ent.d_name), "%s", e->d_name);
	return &s->ent;
}

int closedir_shim(dir_shim *s) {
	int r = closedir(s->dir);
	free(s);
	return r;
}

/* ---- memory mapping ----------------------------------------------------- */

void *mmap_shim(void *addr, size_t len, int prot, int flags, int fd, long off) {
	(void)addr; (void)prot; (void)flags;
	size_t size = (len + 0xfff) & ~0xfffu;
	void *p = memalign(0x1000, size);
	if (!p)
		return (void *)-1;
	memset(p, 0, size);
	if (fd >= 0) {
		long old = lseek(fd, 0, SEEK_CUR);
		lseek(fd, off, SEEK_SET);
		size_t got = 0;
		while (got < len) {
			int n = read(fd, (char *)p + got, len - got);
			if (n <= 0)
				break;
			got += n;
		}
		lseek(fd, old, SEEK_SET);
	}
	return p;
}

int munmap_shim(void *addr, size_t len) {
	(void)len;
	free(addr);
	return 0;
}

/* ---- time: bionic's time_t and timeval are 32-bit ----------------------- */

int32_t time_shim(int32_t *out) {
	int32_t t = (int32_t)time(NULL);
	if (out)
		*out = t;
	return t;
}

struct tm *gmtime_shim(const int32_t *t) {
	time_t v = *t;
	return gmtime(&v);
}

struct tm *localtime_shim(const int32_t *t) {
	time_t v = *t;
	return localtime(&v);
}

int32_t mktime_shim(struct tm *tm) { return (int32_t)mktime(tm); }

SFP double difftime_shim(int32_t a, int32_t b) { return (double)a - (double)b; }

int gettimeofday_shim(int32_t *tv, void *tz) {
	(void)tz;
	uint64_t us = plat_time_us();
	/* Offset by wall-clock seconds so seeds differ between runs. */
	static int32_t base;
	if (!base)
		base = (int32_t)time(NULL) - (int32_t)(us / 1000000);
	tv[0] = base + (int32_t)(us / 1000000);
	tv[1] = (int32_t)(us % 1000000);
	return 0;
}

long clock_shim(void) { return (long)plat_time_us(); } /* CLOCKS_PER_SEC is 1e6 on bionic */

int usleep_shim(unsigned us) {
	plat_sleep_us(us);
	return 0;
}

/* ---- misc --------------------------------------------------------------- */

long sysconf_shim(int name) {
	switch (name) {
	case 0x27: /* _SC_PAGESIZE */
	case 0x28: /* _SC_PAGE_SIZE */
		return 4096;
	case 0x60: /* _SC_NPROCESSORS_CONF */
	case 0x61: /* _SC_NPROCESSORS_ONLN */
		return 3;
	case 0x62: /* _SC_PHYS_PAGES */
		return (256 * 1024 * 1024) / 4096;
	}
	return -1;
}

int *errno_shim(void) { return &errno; }

char *getenv_shim(const char *name) { (void)name; return NULL; }
int system_shim(const char *cmd) { (void)cmd; return -1; }
int getpid_shim(void) { return 1; }
int raise_shim(int sig) { plat_fatal("raise(%d)", sig); }
void abort_shim(void) { plat_fatal("the game called abort()"); }
void assert2_shim(const char *file, int line, const char *func, const char *expr) {
	plat_fatal("assertion failed in the game: %s (%s:%d, %s)", expr, file, line, func);
}

/* Destructors of the game's globals: never run, the process just ends. */
int cxa_atexit_shim(void (*fn)(void *), void *arg, void *dso) { (void)fn; (void)arg; (void)dso; return 0; }

/* The C++ runtime in newer builds opens libc.so to look up one optional
 * function when it is about to abort with a message (after printing that
 * message to stderr), and copes with not finding it. */
void *dlopen_shim(const char *name, int flags) { (void)name; (void)flags; return NULL; }
void *dlsym_shim(void *handle, const char *name) { (void)handle; (void)name; return NULL; }
int dlclose_shim(void *handle) { (void)handle; return 0; }
void exit_shim(int code) { plat_log("exit(%d)\n", code); android_request_quit(); exit(code); }
void stack_chk_fail_shim(void) { plat_fatal("stack corruption detected"); }
void pure_virtual_shim(void) { plat_fatal("pure virtual call"); }
int ret0_shim(void) { return 0; }
int retm1_shim(void) { return -1; }

char *getcwd_shim(char *buf, size_t size) {
	snprintf(buf, size, "%s", plat_data_path());
	return buf;
}

int atexit_shim(void *obj, void (*fn)(void *), void *dso) { (void)obj; (void)fn; (void)dso; return 0; }
void cxa_finalize_shim(void *dso) { (void)dso; }

int android_log_print_shim(int prio, const char *tag, const char *fmt, ...) {
	char buf[1024];
	va_list va;
	(void)prio;
	va_start(va, fmt);
	vsnprintf(buf, sizeof(buf), fmt, va);
	va_end(va);
	plat_log("[%s] %s\n", tag ? tag : "", buf);
	return 0;
}

/* C++ exception unwinder in the game asks where its unwind tables are. */
uintptr_t find_exidx_shim(uintptr_t pc, int *count) {
	uintptr_t base;
	(void)pc;
	plat_module_exidx(&base, count);
	return base;
}

/* lrand48/srand48 are missing from some libcs; LCG matches the POSIX one. */
static uint64_t rand48_state = 0x1234ABCD330EULL;
void srand48_shim(long seed) { rand48_state = ((uint64_t)(uint32_t)seed << 16) | 0x330E; }
long lrand48_shim(void) {
	rand48_state = (rand48_state * 0x5DEECE66DULL + 0xB) & 0xFFFFFFFFFFFFULL;
	return (long)(rand48_state >> 17);
}

/* ---- bionic's ctype tables ---------------------------------------------- */

#define _U 0x01
#define _L 0x02
#define _N 0x04
#define _S 0x08
#define _P 0x10
#define _C 0x20
#define _X 0x40
#define _B 0x80

static char ctype_tab[1 + 256];
static short tolower_tab[1 + 256];
static short toupper_tab[1 + 256];
const char *bionic_ctype = ctype_tab;
const short *bionic_tolower_tab = tolower_tab;
const short *bionic_toupper_tab = toupper_tab;

void libc_shim_init(void) {
	tolower_tab[0] = toupper_tab[0] = -1;
	for (int c = 0; c < 256; c++) {
		char f = 0;
		if (c < 128) {
			if (c >= 'A' && c <= 'Z') f |= _U;
			if (c >= 'a' && c <= 'z') f |= _L;
			if (c >= '0' && c <= '9') f |= _N;
			if ((c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f')) f |= _X;
			if (c == ' ' || (c >= 9 && c <= 13)) f |= _S;
			if (c < 32 || c == 127) f |= _C;
			if (c == ' ') f |= _B;
			if (c > 32 && c < 127 && !(f & (_U | _L | _N))) f |= _P;
		}
		ctype_tab[1 + c] = f;
		tolower_tab[1 + c] = (c >= 'A' && c <= 'Z') ? c + 32 : c;
		toupper_tab[1 + c] = (c >= 'a' && c <= 'z') ? c - 32 : c;
	}
}
