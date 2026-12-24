/*
 * gl_stub.c -- a GLES2 that draws nothing.  It hands out object names,
 * reports success, and records what the game asked for, so the rest of the
 * loader can be exercised under qemu without a GPU.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../source/shim/shim.h"
#include "host.h"

static unsigned next_name = 1;
static int verbose;

static struct {
	unsigned draws, tex_uploads, compressed_uploads, shaders, programs, fbos;
} stats;

#define MAX_BUFFERS 4096
static struct {
	void *map;
	int size;
} buffers[MAX_BUFFERS];
static unsigned bound_buffer[2];

#define V(...) do { if (verbose) fprintf(stderr, "GL " __VA_ARGS__); } while (0)

static void gen(int n, unsigned *out) {
	for (int i = 0; i < n; i++)
		out[i] = next_name++;
}

static void glActiveTexture(unsigned t) { (void)t; }
static void glAttachShader(unsigned p, unsigned s) { (void)p; (void)s; }
static void glBindBuffer(unsigned target, unsigned b) { bound_buffer[target == 0x8893] = b; }
static void glBindFramebuffer(unsigned t, unsigned f) { V("BindFramebuffer %u\n", f); (void)t; }
static void glBindRenderbuffer(unsigned t, unsigned r) { (void)t; (void)r; }
static void glBindTexture(unsigned t, unsigned x) { (void)t; (void)x; }
static void glBlendFunc(unsigned s, unsigned d) { (void)s; (void)d; }
static void glBufferData(unsigned target, int size, const void *data, unsigned usage) {
	unsigned b = bound_buffer[target == 0x8893];
	(void)data; (void)usage;
	if (b < MAX_BUFFERS) {
		buffers[b].size = size;
		buffers[b].map = realloc(buffers[b].map, size > 0 ? size : 1);
	}
}
static unsigned glCheckFramebufferStatus(unsigned t) { (void)t; return 0x8CD5; }
static void glClear(unsigned mask) { (void)mask; }
static SFP void glClearColor(float r, float g, float b, float a) { V("ClearColor %.2f %.2f %.2f %.2f\n", r, g, b, a); }
static void glColorMask(int r, int g, int b, int a) { (void)r; (void)g; (void)b; (void)a; }
static void glCompileShader(unsigned s) { (void)s; }
static void glCompressedTexImage2D(unsigned target, int level, unsigned fmt, int w, int h, int border, int size, const void *data) {
	(void)target; (void)border; (void)data;
	stats.compressed_uploads++;
	fprintf(stderr, "GL CompressedTexImage2D level=%d fmt=0x%04x %dx%d size=%d\n", level, fmt, w, h, size);
}
static unsigned glCreateProgram(void) { stats.programs++; return next_name++; }
static unsigned glCreateShader(unsigned type) { stats.shaders++; return (next_name++ << 1) | (type == 0x8B31); }
static void glDeleteBuffers(int n, const unsigned *b) { (void)n; (void)b; }
static void glDeleteProgram(unsigned p) { (void)p; }
static void glDeleteShader(unsigned s) { (void)s; }
static void glDeleteTextures(int n, const unsigned *t) { (void)n; (void)t; }
static void glDepthMask(int f) { (void)f; }
static void glDetachShader(unsigned p, unsigned s) { (void)p; (void)s; }
static void glDisable(unsigned cap) { (void)cap; }
static void glDisableVertexAttribArray(unsigned i) { (void)i; }
static void glDrawArrays(unsigned mode, int first, int count) { (void)mode; (void)first; (void)count; stats.draws++; }
static void glDrawElements(unsigned mode, int count, unsigned type, const void *idx) { (void)mode; (void)count; (void)type; (void)idx; stats.draws++; }
static void glEnable(unsigned cap) { (void)cap; }
static void glEnableVertexAttribArray(unsigned i) { (void)i; }
static void glFramebufferRenderbuffer(unsigned t, unsigned a, unsigned rt, unsigned r) { (void)t; (void)a; (void)rt; (void)r; }
static void glFramebufferTexture2D(unsigned t, unsigned a, unsigned tt, unsigned tex, int level) { (void)t; (void)a; (void)tt; (void)tex; (void)level; }
static void glGenBuffers(int n, unsigned *out) { gen(n, out); }
static void glGenFramebuffers(int n, unsigned *out) { gen(n, out); stats.fbos += n; }
static void glGenRenderbuffers(int n, unsigned *out) { gen(n, out); }
static void glGenTextures(int n, unsigned *out) { gen(n, out); }

static int name_slot(const char *name) {
	/* stable small ints per name, so repeated lookups agree */
	static char names[128][48];
	static int n;
	for (int i = 0; i < n; i++)
		if (!strcmp(names[i], name))
			return i;
	if (n < 128) {
		snprintf(names[n], sizeof(names[n]), "%s", name);
		return n++;
	}
	return 0;
}
static int glGetAttribLocation(unsigned p, const char *name) { (void)p; V("GetAttribLocation %s\n", name); return name_slot(name) % 8; }
static int glGetUniformLocation(unsigned p, const char *name) { (void)p; V("GetUniformLocation %s\n", name); return name_slot(name); }

static void glGetIntegerv(unsigned pname, int *out) {
	switch (pname) {
	case 0x0D33: *out = 4096; break; /* MAX_TEXTURE_SIZE */
	case 0x8872: *out = 8; break;    /* MAX_TEXTURE_IMAGE_UNITS */
	case 0x8869: *out = 8; break;    /* MAX_VERTEX_ATTRIBS */
	case 0x0BA2: out[0] = out[1] = 0; out[2] = SCREEN_W; out[3] = SCREEN_H; break; /* VIEWPORT */
	default:
		fprintf(stderr, "GL GetIntegerv 0x%04x\n", pname);
		*out = 0;
	}
}
static void glGetShaderInfoLog(unsigned s, int max, int *len, char *log) { (void)s; if (len) *len = 0; if (max > 0) log[0] = 0; }
static void glGetShaderiv(unsigned s, unsigned pname, int *out) { (void)s; *out = (pname == 0x8B81) ? 1 : 0; }
static const char *glGetString(unsigned name) {
	const char *ext = getenv("GS_GL_EXTENSIONS");
	switch (name) {
	case 0x1F00: return "Host";
	case 0x1F01: return "Stub GLES2";
	case 0x1F02: return "OpenGL ES 2.0";
	case 0x1F03: return ext ? ext : gl_shim_extensions();
	}
	return "";
}
static unsigned char glIsEnabled(unsigned cap) { (void)cap; return 0; }
static void glLinkProgram(unsigned p) { (void)p; }
static void *glMapBufferOES(unsigned target, unsigned access) {
	unsigned b = bound_buffer[target == 0x8893];
	(void)access;
	return b < MAX_BUFFERS ? buffers[b].map : NULL;
}
static unsigned char glUnmapBufferOES(unsigned target) { (void)target; return 1; }
static void glPixelStorei(unsigned p, int v) { (void)p; (void)v; }
static void glRenderbufferStorage(unsigned t, unsigned fmt, int w, int h) { (void)t; fprintf(stderr, "GL RenderbufferStorage fmt=0x%04x %dx%d\n", fmt, w, h); }
static void glScissor(int x, int y, int w, int h) { (void)x; (void)y; (void)w; (void)h; }

static void glShaderSource(unsigned shader, int count, const char *const *strings, const int *lengths) {
	char *flat = gl_shim_flatten_shader(count, strings, lengths);
	const char *dir = getenv("GS_SHADER_DUMP");
	if (dir) {
		char path[512];
		static int n;
		snprintf(path, sizeof(path), "%s/%03d_%s.glsl", dir, n++, (shader & 1) ? "vert" : "frag");
		FILE *f = fopen(path, "w");
		if (f) {
			fprintf(f, "// %d source strings\n", count);
			fputs(flat, f);
			fclose(f);
		}
	}
	free(flat);
}

static void glTexImage2D(unsigned target, int level, int ifmt, int w, int h, int border, unsigned fmt, unsigned type, const void *data) {
	(void)target; (void)border;
	stats.tex_uploads++;
	fprintf(stderr, "GL TexImage2D level=%d ifmt=0x%04x %dx%d fmt=0x%04x type=0x%04x data=%s\n", level, ifmt, w, h, fmt, type, data ? "yes" : "null");
}
static SFP void glTexParameterf(unsigned t, unsigned p, float v) { (void)t; (void)p; (void)v; }
static void glTexParameteri(unsigned t, unsigned p, int v) { (void)t; (void)p; (void)v; }
static void glTexSubImage2D(unsigned target, int level, int x, int y, int w, int h, unsigned fmt, unsigned type, const void *data) {
	(void)target; (void)level; (void)x; (void)y; (void)data;
	V("TexSubImage2D %dx%d fmt=0x%04x type=0x%04x\n", w, h, fmt, type);
}
static SFP void glUniform1f(int loc, float v) { (void)loc; (void)v; }
static void glUniform1i(int loc, int v) { (void)loc; (void)v; }
static void glUniform2fv(int loc, int n, const float *v) { (void)loc; (void)n; (void)v; }
static void glUniform3fv(int loc, int n, const float *v) { (void)loc; (void)n; (void)v; }
static SFP void glUniform4f(int loc, float a, float b, float c, float d) { (void)loc; (void)a; (void)b; (void)c; (void)d; }
static void glUniform4fv(int loc, int n, const float *v) { (void)loc; (void)n; (void)v; }
static void glUniformMatrix4fv(int loc, int n, unsigned char transpose, const float *v) { (void)loc; (void)n; (void)transpose; (void)v; }
static void glUseProgram(unsigned p) { (void)p; }
static void glVertexAttribPointer(unsigned i, int size, unsigned type, unsigned char norm, int stride, const void *ptr) { (void)i; (void)size; (void)type; (void)norm; (void)stride; (void)ptr; }
static void glViewport(int x, int y, int w, int h) { V("Viewport %d %d %d %d\n", x, y, w, h); }

void gl_backend_swap(int frame) {
	if (frame % 30 != 0 && frame >= 5)
		return;
	fprintf(stderr, "frame %d: draws=%u textures=%u compressed=%u shaders=%u programs=%u fbos=%u\n", frame, stats.draws,
	        stats.tex_uploads, stats.compressed_uploads, stats.shaders, stats.programs, stats.fbos);
	stats.draws = 0;
}

void gl_backend_init(void) { verbose = getenv("GS_GL_VERBOSE") != NULL; }

static void glBufferSubData(unsigned target, long offset, long size, const void *data) { (void)target; (void)offset; (void)size; (void)data; }
static void glCullFace(unsigned mode) { (void)mode; }
static void glDeleteFramebuffers(int n, const unsigned *ids) { (void)n; (void)ids; }
static void glFinish(void) {}
static SFP void glLineWidth(float w) { (void)w; }

#define G(name) { #name, (uintptr_t)&name }
const shim_symbol gl_symbols[] = {
	G(glActiveTexture), G(glAttachShader), G(glBindBuffer), G(glBindFramebuffer), G(glBindRenderbuffer), G(glBindTexture),
	G(glBlendFunc), G(glBufferData), G(glCheckFramebufferStatus), G(glClear), G(glClearColor), G(glColorMask),
	G(glCompileShader), G(glCompressedTexImage2D), G(glCreateProgram), G(glCreateShader), G(glDeleteBuffers),
	G(glDeleteProgram), G(glDeleteShader), G(glDeleteTextures), G(glDepthMask), G(glDetachShader), G(glDisable),
	G(glDisableVertexAttribArray), G(glDrawArrays), G(glDrawElements), G(glEnable), G(glEnableVertexAttribArray),
	G(glFramebufferRenderbuffer), G(glFramebufferTexture2D), G(glGenBuffers), G(glGenFramebuffers), G(glGenRenderbuffers),
	G(glGenTextures), G(glGetAttribLocation), G(glGetIntegerv), G(glGetShaderInfoLog), G(glGetShaderiv), G(glGetString),
	G(glGetUniformLocation), G(glIsEnabled), G(glLinkProgram), G(glMapBufferOES), G(glPixelStorei), G(glRenderbufferStorage),
	G(glScissor), G(glShaderSource), G(glTexImage2D), G(glTexParameterf), G(glTexParameteri), G(glTexSubImage2D),
	G(glUniform1f), G(glUniform1i), G(glUniform2fv), G(glUniform3fv), G(glUniform4f), G(glUniform4fv), G(glUniformMatrix4fv),
	G(glUnmapBufferOES), G(glUseProgram), G(glVertexAttribPointer), G(glViewport),
	G(glBufferSubData), G(glCullFace), G(glDeleteFramebuffers), G(glFinish), G(glLineWidth),
};
const int gl_symbols_count = sizeof(gl_symbols) / sizeof(gl_symbols[0]);
void pointer_draw(float x, float y, float focus_radius) { (void)x; (void)y; (void)focus_radius; }
void overlay_begin(float r, float g, float b) { (void)r; (void)g; (void)b; }
void overlay_rect(float x, float y, float w, float h, float r, float g, float b) { (void)x; (void)y; (void)w; (void)h; (void)r; (void)g; (void)b; }
void overlay_text(float x, float y, float scale, const char *text, float r, float g, float b) { (void)x; (void)y; (void)scale; (void)text; (void)r; (void)g; (void)b; }
