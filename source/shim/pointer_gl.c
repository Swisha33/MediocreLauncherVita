/*
 * pointer_gl.c -- the loader's own drawing: the menu pointer on top of the
 * game's finished frame, and the launcher's list before a game runs.
 *
 * The game keeps track of the GL state it has set, so for the pointer
 * everything touched here is read back first and put back afterwards.
 */
#include <math.h>

#ifdef __vita__
#include <vitaGL.h>
#else
#include <GLES2/gl2.h>
#endif

#include "shim.h"
#include "../../third_party/font8x8/font8x8_basic.h"

#define SEGMENTS 32

static GLuint program;
static GLint u_place, u_color;
static int failed;
static GLfloat disc[(SEGMENTS + 2) * 2];

static GLuint compile(GLenum type, const char *src) {
	GLuint s = glCreateShader(type);
	GLint ok = GL_FALSE;
	glShaderSource(s, 1, &src, NULL);
	glCompileShader(s);
	glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
	return ok ? s : 0;
}

static int setup(void) {
	GLuint vs = compile(GL_VERTEX_SHADER,
		"attribute vec2 a_pos;\n"
		"uniform vec4 u_place;\n"
		"void main() { gl_Position = vec4(a_pos * u_place.zw + u_place.xy, 0.0, 1.0); }\n");
	GLuint fs = compile(GL_FRAGMENT_SHADER,
		"precision mediump float;\n"
		"uniform vec4 u_color;\n"
		"void main() { gl_FragColor = u_color; }\n");
	GLint ok = GL_FALSE;
	if (!vs || !fs)
		return -1;
	program = glCreateProgram();
	glAttachShader(program, vs);
	glAttachShader(program, fs);
	glBindAttribLocation(program, 0, "a_pos");
	glLinkProgram(program);
	glGetProgramiv(program, GL_LINK_STATUS, &ok);
	if (!ok)
		return -1;
	u_place = glGetUniformLocation(program, "u_place");
	u_color = glGetUniformLocation(program, "u_color");

	disc[0] = disc[1] = 0;
	for (int i = 0; i <= SEGMENTS; i++) {
		float a = i * 2 * (float)M_PI / SEGMENTS;
		disc[2 + i * 2] = cosf(a);
		disc[3 + i * 2] = sinf(a);
	}
	return 0;
}

static void draw_disc(float x, float y, float radius, float r, float g, float b) {
	glUniform4f(u_place, x * 2 / SCREEN_W - 1, 1 - y * 2 / SCREEN_H, radius * 2 / SCREEN_W, radius * 2 / SCREEN_H);
	glUniform4f(u_color, r, g, b, 1);
	glDrawArrays(GL_TRIANGLE_FAN, 0, SEGMENTS + 2);
}

/* A band between two radii, built in pixels around the origin. */
static void draw_ring(float x, float y, float inner, float outer, float r, float g, float b) {
	static GLfloat band[(SEGMENTS + 1) * 4];
	for (int i = 0; i <= SEGMENTS; i++) {
		band[i * 4 + 0] = disc[2 + i * 2] * inner;
		band[i * 4 + 1] = disc[3 + i * 2] * inner;
		band[i * 4 + 2] = disc[2 + i * 2] * outer;
		band[i * 4 + 3] = disc[3 + i * 2] * outer;
	}
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, band);
	glUniform4f(u_place, x * 2 / SCREEN_W - 1, 1 - y * 2 / SCREEN_H, 2.0f / SCREEN_W, 2.0f / SCREEN_H);
	glUniform4f(u_color, r, g, b, 1);
	glDrawArrays(GL_TRIANGLE_STRIP, 0, (SEGMENTS + 1) * 2);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, disc);
}

void pointer_draw(float x, float y, float focus_radius) {
	if (failed)
		return;
	if (!program && setup() < 0) {
		plat_log("the menu pointer's shader did not build; the pointer will be invisible\n");
		failed = 1;
		return;
	}

	GLint prog, array_buffer, fbo, viewport[4];
	GLint a_on, a_size, a_type, a_norm, a_stride, a_buffer;
	void *a_ptr;
	GLboolean blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST);
	GLboolean cull = glIsEnabled(GL_CULL_FACE), scissor = glIsEnabled(GL_SCISSOR_TEST);
	glGetIntegerv(GL_CURRENT_PROGRAM, &prog);
	glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &array_buffer);
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
	glGetIntegerv(GL_VIEWPORT, viewport);
	glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_ENABLED, &a_on);
	glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_SIZE, &a_size);
	glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_TYPE, &a_type);
	glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_NORMALIZED, &a_norm);
	glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_STRIDE, &a_stride);
	glGetVertexAttribiv(0, GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &a_buffer);
	glGetVertexAttribPointerv(0, GL_VERTEX_ATTRIB_ARRAY_POINTER, &a_ptr);

	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(0, 0, SCREEN_W, SCREEN_H);
	glDisable(GL_BLEND);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glDisable(GL_SCISSOR_TEST);
	glUseProgram(program);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glEnableVertexAttribArray(0);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, disc);

	if (focus_radius > 0) {
		draw_ring(x, y, focus_radius - 2, focus_radius + 6, 0.1f, 0.1f, 0.1f);
		draw_ring(x, y, focus_radius, focus_radius + 4, 1, 0.75f, 0.1f);
	}

	/* a white ring with a dark rim and centre shows on any background */
	draw_disc(x, y, 13, 0.1f, 0.1f, 0.1f);
	draw_disc(x, y, 11, 1, 1, 1);
	draw_disc(x, y, 6, 0.1f, 0.1f, 0.1f);
	draw_disc(x, y, 3, 1, 0.75f, 0.1f);

	glBindBuffer(GL_ARRAY_BUFFER, a_buffer);
	if (a_size)
		glVertexAttribPointer(0, a_size, a_type, a_norm, a_stride, a_ptr);
	if (!a_on)
		glDisableVertexAttribArray(0);
	glBindBuffer(GL_ARRAY_BUFFER, array_buffer);
	glUseProgram(prog);
	if (blend) glEnable(GL_BLEND);
	if (depth) glEnable(GL_DEPTH_TEST);
	if (cull) glEnable(GL_CULL_FACE);
	if (scissor) glEnable(GL_SCISSOR_TEST);
	glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
	glBindFramebuffer(GL_FRAMEBUFFER, fbo);
}

/* ---- the launcher's screen ---------------------------------------------- */

#define MAX_QUADS 4096
static GLfloat quads[MAX_QUADS * 12];

static void draw_quads(int count, float r, float g, float b) {
	if (!count)
		return;
	/* pixels, origin top left */
	glUniform4f(u_place, -1, 1, 2.0f / SCREEN_W, -2.0f / SCREEN_H);
	glUniform4f(u_color, r, g, b, 1);
	glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, quads);
	glDrawArrays(GL_TRIANGLES, 0, count * 6);
}

static int add_quad(int count, float x, float y, float w, float h) {
	if (count >= MAX_QUADS)
		return count;
	GLfloat *q = &quads[count * 12];
	q[0] = x;     q[1] = y;
	q[2] = x + w; q[3] = y;
	q[4] = x;     q[5] = y + h;
	q[6] = x + w; q[7] = y;
	q[8] = x + w; q[9] = y + h;
	q[10] = x;    q[11] = y + h;
	return count + 1;
}

void overlay_begin(float r, float g, float b) {
	if (failed || (!program && setup() < 0)) {
		failed = 1;
		return;
	}
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	glViewport(0, 0, SCREEN_W, SCREEN_H);
	glDisable(GL_BLEND);
	glDisable(GL_DEPTH_TEST);
	glDisable(GL_CULL_FACE);
	glDisable(GL_SCISSOR_TEST);
	glClearColor(r, g, b, 1);
	glClear(GL_COLOR_BUFFER_BIT);
	glUseProgram(program);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glEnableVertexAttribArray(0);
}

void overlay_rect(float x, float y, float w, float h, float r, float g, float b) {
	if (!failed)
		draw_quads(add_quad(0, x, y, w, h), r, g, b);
}

void overlay_text(float x, float y, float scale, const char *text, float r, float g, float b) {
	int count = 0;
	if (failed)
		return;
	for (; *text; text++, x += 8 * scale) {
		const char *glyph = font8x8_basic[*text & 0x7f];
		for (int row = 0; row < 8; row++) {
			/* one quad per run of set pixels */
			for (int col = 0; col < 8; col++) {
				int start = col;
				while (col < 8 && (glyph[row] >> col) & 1)
					col++;
				if (col > start)
					count = add_quad(count, x + start * scale, y + row * scale, (col - start) * scale, scale);
			}
		}
	}
	draw_quads(count, r, g, b);
}
