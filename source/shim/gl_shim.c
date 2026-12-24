/*
 * gl_shim.c -- GL helpers shared by every backend.
 *
 * The game keeps a vertex and a fragment shader in one file and, before
 * compiling, rewrites the "#ifdef VERTEX" / "#ifdef FRAGMENT" guards into
 * "#if 1" / "#if 0".  Those constant blocks are resolved here, so the shader
 * compiler only ever sees one plain stage with no preprocessor work left.
 */
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "shim.h"

#define MAX_DEPTH 16

/*
 * The game copies GL_EXTENSIONS into a fixed-size buffer on the stack while
 * probing the GPU, and a full-length extension string overruns it.  It only
 * looks for vendor texture-compression formats that it then does not use, so
 * it is told about the one extension it actually calls into.
 */
const char *gl_shim_extensions(void) { return "GL_OES_mapbuffer"; }

static const char *skip_blank(const char *p, const char *end) {
	while (p < end && (*p == ' ' || *p == '\t'))
		p++;
	return p;
}

static int word_len(const char *p, const char *end) {
	int n = 0;
	while (p + n < end && (isalnum((unsigned char)p[n]) || p[n] == '_'))
		n++;
	return n;
}

char *gl_shim_flatten_shader(int count, const char *const *strings, const int *lengths) {
	size_t total = 0;
	for (int i = 0; i < count; i++)
		total += (lengths && lengths[i] >= 0) ? (size_t)lengths[i] : strlen(strings[i]);

	char *src = malloc(total + 2), *out = malloc(total + 2);
	size_t pos = 0;
	for (int i = 0; i < count; i++) {
		size_t n = (lengths && lengths[i] >= 0) ? (size_t)lengths[i] : strlen(strings[i]);
		memcpy(src + pos, strings[i], n);
		pos += n;
	}
	src[pos] = 0;

	/* For each open conditional: is it a constant one, and what to restore. */
	int ours[MAX_DEPTH], live[MAX_DEPTH], depth = 0;
	int emitting = 1;
	char *o = out;
	const char *p = src, *end = src + pos;

	while (p < end) {
		const char *eol = memchr(p, '\n', end - p);
		const char *next = eol ? eol + 1 : end;
		const char *q = skip_blank(p, next);
		int handled = 0;

		if (q < next && *q == '#') {
			q = skip_blank(q + 1, next);
			int dl = word_len(q, next);
			const char *arg = skip_blank(q + dl, next);
			int al = word_len(arg, next);
			const char *rest = skip_blank(arg + al, next);
			int arg_ends = rest >= next || *rest == '\n' || *rest == '\r';

			if (dl == 2 && !strncmp(q, "if", 2)) {
				int constant = al == 1 && (arg[0] == '0' || arg[0] == '1') && arg_ends;
				if (depth < MAX_DEPTH) {
					ours[depth] = constant;
					live[depth] = emitting;
					depth++;
					if (constant) {
						emitting = emitting && arg[0] == '1';
						handled = 1;
					}
				}
			} else if ((dl == 5 && !strncmp(q, "ifdef", 5)) || (dl == 6 && !strncmp(q, "ifndef", 6))) {
				if (depth < MAX_DEPTH) {
					ours[depth] = 0;
					live[depth] = emitting;
					depth++;
				}
			} else if (dl == 4 && !strncmp(q, "else", 4)) {
				if (depth > 0 && ours[depth - 1]) {
					emitting = live[depth - 1] && !emitting;
					handled = 1;
				}
			} else if (dl == 5 && !strncmp(q, "endif", 5)) {
				if (depth > 0) {
					depth--;
					if (ours[depth]) {
						emitting = live[depth];
						handled = 1;
					}
				}
			}
		}

		if (handled || !emitting) {
			*o++ = '\n'; /* keep line numbers meaningful in compiler errors */
		} else {
			memcpy(o, p, next - p);
			o += next - p;
		}
		p = next;
	}
	*o = 0;
	free(src);
	return out;
}
