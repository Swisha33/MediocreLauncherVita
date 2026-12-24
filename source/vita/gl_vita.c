/*
 * gl_vita.c -- the game's GLES2 imports, backed by vitaGL.
 *
 * Most calls go straight through.  The wrappers here exist for the float
 * calling convention, for the OES names vitaGL exposes under their core
 * names, and for shader sources, which are flattened to a single stage
 * before vitaGL's GLSL translator sees them.
 */
#include <stdlib.h>
#include <vitaGL.h>

#include "../shim/shim.h"

static SFP void glClearColor_sfp(float r, float g, float b, float a) { glClearColor(r, g, b, a); }
static SFP void glTexParameterf_sfp(GLenum target, GLenum pname, float v) { glTexParameterf(target, pname, v); }
static SFP void glUniform1f_sfp(GLint loc, float v) { glUniform1f(loc, v); }
static SFP void glUniform4f_sfp(GLint loc, float a, float b, float c, float d) { glUniform4f(loc, a, b, c, d); }

static void glShaderSource_flat(GLuint shader, GLsizei count, const GLchar *const *strings, const GLint *lengths) {
	char *flat = gl_shim_flatten_shader(count, strings, lengths);
	const GLchar *src = flat;
	glShaderSource(shader, 1, &src, NULL);
	free(flat);
}

static void *glMapBufferOES_shim(GLenum target, GLenum access) { return glMapBuffer(target, access); }
static GLboolean glUnmapBufferOES_shim(GLenum target) { return glUnmapBuffer(target); }

/* vitaGL has no glDetachShader; programs keep their shaders until deleted. */
static void glDetachShader_noop(GLuint program, GLuint shader) { (void)program; (void)shader; }

static void glCompileShader_logged(GLuint shader) {
	glCompileShader(shader);
	GLint ok = GL_TRUE;
	glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
	if (!ok) {
		char log[1024];
		GLsizei len = 0;
		log[0] = 0;
		glGetShaderInfoLog(shader, sizeof(log) - 1, &len, log);
		plat_log("shader %u failed to compile:\n%s\n", shader, log);
	}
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

/*
 * Depth textures as render targets (shadow maps; Does Not Commute) are not
 * something vitaGL can do: a framebuffer with nothing but a depth texture
 * attached has no colour target, and the first clear of it crashes.
 *
 * The depth texture is quietly made an ordinary colour texture and attached
 * as the colour target instead.  The game clears it to white before drawing
 * its shadow casters, and white reads back as "as far away as it gets", so
 * nothing ends up in shadow.  The framebuffer is also reported as
 * unsupported, which is the game's cue to stop using shadows.
 */
#define MAX_DEPTH_ONLY 8
static GLuint bound_fb, depth_only_fb[MAX_DEPTH_ONLY];

static int is_depth_only(GLuint fb) {
	for (int i = 0; i < MAX_DEPTH_ONLY; i++)
		if (fb && depth_only_fb[i] == fb)
			return 1;
	return 0;
}

static void bind_framebuffer(GLenum target, GLuint fb) {
	bound_fb = fb;
	glBindFramebuffer(target, fb);
}

static void delete_framebuffers(GLsizei n, const GLuint *fbs) {
	for (GLsizei k = 0; k < n; k++)
		for (int i = 0; i < MAX_DEPTH_ONLY; i++)
			if (fbs[k] && depth_only_fb[i] == fbs[k])
				depth_only_fb[i] = 0;
	glDeleteFramebuffers(n, fbs);
}

static void tex_image_2d(GLenum target, GLint level, GLint internal, GLsizei w, GLsizei h, GLint border, GLenum format,
                         GLenum type, const void *data) {
	if (format == GL_DEPTH_COMPONENT) {
		glTexImage2D(target, level, GL_RGBA, w, h, border, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		return;
	}
	glTexImage2D(target, level, internal, w, h, border, format, type, data);
}

static void framebuffer_texture_2d(GLenum target, GLenum attachment, GLenum textarget, GLuint tex, GLint level) {
	if (attachment == GL_DEPTH_ATTACHMENT) {
		if (!is_depth_only(bound_fb))
			for (int i = 0; i < MAX_DEPTH_ONLY; i++)
				if (!depth_only_fb[i]) {
					depth_only_fb[i] = bound_fb;
					break;
				}
		plat_log("gl: depth texture target, shadows off\n");
		attachment = GL_COLOR_ATTACHMENT0;
	}
	glFramebufferTexture2D(target, attachment, textarget, tex, level);
}

static GLenum check_framebuffer_status(GLenum target) {
	if (is_depth_only(bound_fb))
		return 0x8CDD; /* GL_FRAMEBUFFER_UNSUPPORTED */
	return glCheckFramebufferStatus(target);
}

#define G(name) { #name, (uintptr_t)&name }
#define W(name, target) { #name, (uintptr_t)&target }

const shim_symbol gl_symbols[] = {
	G(glActiveTexture), G(glAttachShader), G(glBindBuffer), W(glBindFramebuffer, bind_framebuffer), G(glBindRenderbuffer), G(glBindTexture),
	G(glBlendFunc), G(glBufferData), W(glCheckFramebufferStatus, check_framebuffer_status), G(glClear), W(glClearColor, glClearColor_sfp),
	G(glColorMask), W(glCompileShader, glCompileShader_logged), G(glCompressedTexImage2D), G(glCreateProgram),
	G(glCreateShader), G(glDeleteBuffers), G(glDeleteProgram), G(glDeleteShader), G(glDeleteTextures), G(glDepthMask),
	W(glDetachShader, glDetachShader_noop), G(glDisable), W(glDisableVertexAttribArray, disable_attrib), G(glDrawArrays), G(glDrawElements), G(glEnable),
	W(glEnableVertexAttribArray, enable_attrib), G(glFramebufferRenderbuffer), W(glFramebufferTexture2D, framebuffer_texture_2d), G(glGenBuffers),
	G(glGenFramebuffers), G(glGenRenderbuffers), G(glGenTextures), G(glGetAttribLocation), G(glGetIntegerv),
	G(glGetShaderInfoLog), G(glGetShaderiv), W(glGetString, get_string), G(glGetUniformLocation), G(glIsEnabled), G(glLinkProgram),
	W(glMapBufferOES, glMapBufferOES_shim), G(glPixelStorei), G(glRenderbufferStorage), G(glScissor),
	W(glShaderSource, glShaderSource_flat), W(glTexImage2D, tex_image_2d), W(glTexParameterf, glTexParameterf_sfp), G(glTexParameteri),
	G(glTexSubImage2D), W(glUniform1f, glUniform1f_sfp), G(glUniform1i), G(glUniform2fv), G(glUniform3fv),
	W(glUniform4f, glUniform4f_sfp), G(glUniform4fv), G(glUniformMatrix4fv), W(glUnmapBufferOES, glUnmapBufferOES_shim),
	G(glUseProgram), W(glVertexAttribPointer, attrib_pointer), G(glViewport),
	G(glBufferSubData), G(glCullFace), W(glDeleteFramebuffers, delete_framebuffers), G(glFinish), W(glLineWidth, glLineWidth_sfp),
};
const int gl_symbols_count = sizeof(gl_symbols) / sizeof(gl_symbols[0]);
