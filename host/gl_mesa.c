/*
 * gl_mesa.c -- renders the game with Mesa's software GLES2 on an offscreen
 * surface and saves chosen frames as PPM images.  Rendering under qemu is
 * slow, so draw calls are only executed on frames that will be captured.
 */
#include <EGL/egl.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../source/shim/shim.h"
#include "host.h"

static EGLDisplay dpy;
static EGLSurface surf;
static int shot_every = 60;
static const char *shot_dir;
static int drawing = 1;

static int want_frame(int frame) { return shot_dir && (frame % shot_every == 0); }

void gl_backend_init(void) {
	static const EGLint cfg_attr[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_RED_SIZE, 8,
		                               EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 16, EGL_NONE };
	static const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
	static const EGLint pb_attr[] = { EGL_WIDTH, SCREEN_W, EGL_HEIGHT, SCREEN_H, EGL_NONE };
	EGLConfig cfg;
	EGLint n = 0;

	shot_dir = getenv("GS_SHOTS");
	if (getenv("GS_SHOT_EVERY"))
		shot_every = atoi(getenv("GS_SHOT_EVERY"));

	dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	if (!eglInitialize(dpy, NULL, NULL) || !eglChooseConfig(dpy, cfg_attr, &cfg, 1, &n) || n < 1)
		plat_fatal("EGL init failed (0x%x)", eglGetError());
	eglBindAPI(EGL_OPENGL_ES_API);
	surf = eglCreatePbufferSurface(dpy, cfg, pb_attr);
	EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
	if (!eglMakeCurrent(dpy, surf, surf, ctx))
		plat_fatal("eglMakeCurrent failed (0x%x)", eglGetError());
	fprintf(stderr, "GL: %s / %s\n", glGetString(GL_RENDERER), glGetString(GL_VERSION));
	drawing = want_frame(1);
}

void gl_backend_swap(int frame) {
	if (want_frame(frame)) {
		static uint8_t pixels[SCREEN_W * SCREEN_H * 4];
		char path[512];
		GLint fbo = 0;
		glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
		glBindFramebuffer(GL_FRAMEBUFFER, 0);
		glReadPixels(0, 0, SCREEN_W, SCREEN_H, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
		glBindFramebuffer(GL_FRAMEBUFFER, fbo);

		snprintf(path, sizeof(path), "%s/frame_%05d.ppm", shot_dir, frame);
		FILE *f = fopen(path, "wb");
		if (f) {
			fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
			for (int y = SCREEN_H - 1; y >= 0; y--)
				for (int x = 0; x < SCREEN_W; x++)
					fwrite(&pixels[(y * SCREEN_W + x) * 4], 1, 3, f);
			fclose(f);
		}
		GLenum err = glGetError();
		fprintf(stderr, "frame %d captured (GL error 0x%x)\n", frame, err);
	}
	drawing = want_frame(frame + 1);
}

/* ---- wrappers ----------------------------------------------------------- */

static SFP void glClearColor_sfp(float r, float g, float b, float a) { glClearColor(r, g, b, a); }
static SFP void glTexParameterf_sfp(GLenum target, GLenum pname, float v) { glTexParameterf(target, pname, v); }
static SFP void glUniform1f_sfp(GLint loc, float v) { glUniform1f(loc, v); }
static SFP void glUniform4f_sfp(GLint loc, float a, float b, float c, float d) { glUniform4f(loc, a, b, c, d); }

static void draw_arrays(GLenum mode, GLint first, GLsizei count) {
	if (drawing)
		glDrawArrays(mode, first, count);
}
static void draw_elements(GLenum mode, GLsizei count, GLenum type, const void *indices) {
	if (drawing)
		glDrawElements(mode, count, type, indices);
}
static void clear(GLbitfield mask) {
	if (drawing)
		glClear(mask);
}

static void shader_source(GLuint shader, GLsizei count, const GLchar *const *strings, const GLint *lengths) {
	char *flat = gl_shim_flatten_shader(count, strings, lengths);
	const GLchar *src = flat;
	glShaderSource(shader, 1, &src, NULL);
	free(flat);
}

static void compile_shader(GLuint shader) {
	GLint ok = 0;
	glCompileShader(shader);
	glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[2048];
		glGetShaderInfoLog(shader, sizeof(log), NULL, log);
		fprintf(stderr, "SHADER COMPILE FAILED:\n%s\n", log);
	}
}

static void link_program(GLuint program) {
	GLint ok = 0;
	glLinkProgram(program);
	glGetProgramiv(program, GL_LINK_STATUS, &ok);
	if (!ok) {
		char log[2048];
		glGetProgramInfoLog(program, sizeof(log), NULL, log);
		fprintf(stderr, "PROGRAM LINK FAILED:\n%s\n", log);
	}
}

/* OES_mapbuffer is an extension in GLES2, so it has to be looked up. */
static void *(*real_map)(GLenum, GLenum);
static GLboolean (*real_unmap)(GLenum);
static void *map_buffer(GLenum target, GLenum access) {
	if (!real_map)
		real_map = (void *)eglGetProcAddress("glMapBufferOES");
	return real_map ? real_map(target, access) : NULL;
}
static GLboolean unmap_buffer(GLenum target) {
	if (!real_unmap)
		real_unmap = (void *)eglGetProcAddress("glUnmapBufferOES");
	return real_unmap ? real_unmap(target) : GL_FALSE;
}

/*
 * The game enables and points attributes without checking that the shader
 * has them, so it regularly passes location -1.  Real drivers reject that
 * with GL_INVALID_VALUE; here it is dropped before it can index anything.
 */
#define MAX_ATTRIBS 16
static void enable_attrib(GLuint index) {
	if (index < MAX_ATTRIBS)
		glEnableVertexAttribArray(index);
}
static void disable_attrib(GLuint index) {
	if (index < MAX_ATTRIBS)
		glDisableVertexAttribArray(index);
}
static void attrib_pointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void *pointer) {
	if (index < MAX_ATTRIBS)
		glVertexAttribPointer(index, size, type, normalized, stride, pointer);
}

static const GLubyte *get_string(GLenum name) {
	if (name == GL_EXTENSIONS)
		return (const GLubyte *)gl_shim_extensions();
	return glGetString(name);
}

static SFP void glLineWidth_sfp(GLfloat w) { glLineWidth(w); }

#define G(name) { #name, (uintptr_t)&name }
#define W(name, target) { #name, (uintptr_t)&target }
const shim_symbol gl_symbols[] = {
	G(glActiveTexture), G(glAttachShader), G(glBindBuffer), G(glBindFramebuffer), G(glBindRenderbuffer), G(glBindTexture),
	G(glBlendFunc), G(glBufferData), G(glCheckFramebufferStatus), W(glClear, clear), W(glClearColor, glClearColor_sfp),
	G(glColorMask), W(glCompileShader, compile_shader), G(glCompressedTexImage2D), G(glCreateProgram), G(glCreateShader),
	G(glDeleteBuffers), G(glDeleteProgram), G(glDeleteShader), G(glDeleteTextures), G(glDepthMask), G(glDetachShader),
	G(glDisable), W(glDisableVertexAttribArray, disable_attrib), W(glDrawArrays, draw_arrays), W(glDrawElements, draw_elements), G(glEnable),
	W(glEnableVertexAttribArray, enable_attrib), G(glFramebufferRenderbuffer), G(glFramebufferTexture2D), G(glGenBuffers),
	G(glGenFramebuffers), G(glGenRenderbuffers), G(glGenTextures), G(glGetAttribLocation), G(glGetIntegerv),
	G(glGetShaderInfoLog), G(glGetShaderiv), W(glGetString, get_string), G(glGetUniformLocation), G(glIsEnabled),
	W(glLinkProgram, link_program), W(glMapBufferOES, map_buffer), G(glPixelStorei), G(glRenderbufferStorage), G(glScissor),
	W(glShaderSource, shader_source), G(glTexImage2D), W(glTexParameterf, glTexParameterf_sfp), G(glTexParameteri),
	G(glTexSubImage2D), W(glUniform1f, glUniform1f_sfp), G(glUniform1i), G(glUniform2fv), G(glUniform3fv),
	W(glUniform4f, glUniform4f_sfp), G(glUniform4fv), G(glUniformMatrix4fv), W(glUnmapBufferOES, unmap_buffer),
	G(glUseProgram), W(glVertexAttribPointer, attrib_pointer), G(glViewport),
	G(glBufferSubData), G(glCullFace), G(glDeleteFramebuffers), G(glFinish), W(glLineWidth, glLineWidth_sfp),
};
const int gl_symbols_count = sizeof(gl_symbols) / sizeof(gl_symbols[0]);
