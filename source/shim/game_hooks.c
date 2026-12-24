/*
 * game_hooks.c -- the one place the loader looks inside the game.
 *
 * The controls need to know whether a level is being played or a menu is
 * up, and nothing the game does through its imports says so: the menu plays
 * a level of its own in the background.  The game object keeps a state for
 * it.  To get at that object, the game's three-instruction "log an info
 * message" method, which is called with it, is replaced by an equivalent
 * that also remembers who called.
 *
 * If the library does not look exactly as expected nothing is touched, and
 * the controls fall back to working without that knowledge.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "shim.h"

#define STATE_OFFSET 0x500 /* Game::State, current */
#define STATE_LEVEL 3
#define DEBUG_OFFSET 24

static void *game;
static void (*debug_log)(void *debug, const char *text, int level);

/* Game::logI(const char *), as the game has it. */
static void log_info(void *self, const char *text) {
	game = self;
	debug_log(*(void **)((char *)self + DEBUG_OFFSET), text, 1);
}

int game_hooks_in_level(void) {
	if (!game)
		return 0; /* still starting up */
	return *(int32_t *)((char *)game + STATE_OFFSET) == STATE_LEVEL;
}

/*
 * ---- what can be tapped --------------------------------------------------
 *
 * Every menu, dialog and map is a GuiBox.  While drawing itself a box hands
 * each of its tappable rectangles to the viewport's pick test.  That test is
 * replaced by an equivalent that also notes where on screen the rectangle
 * is, which gives the controls the list of things the d-pad can jump to.
 */
#define VIEWPORT_PICK_COUNT 224 /* QiArray<int> of the ids being picked for */
#define VIEWPORT_PICK_DATA 232

static int (*pick_tri)(void *viewport, int id, const float *a, const float *b, const float *c);
static void (*project)(float out[3], const void *viewport, const float in[3]);
static int (*box_is_active)(void *box); /* enabled, and not behind a modal box */

static game_target targets[2][GAME_MAX_TARGETS];
static int target_count[2];
static int collecting; /* which of the two lists this frame fills */
static int dump_targets;

static void note_target(void *viewport, const float *a, const float *b) {
	int depth = *(int32_t *)((char *)viewport + VIEWPORT_PICK_COUNT);
	void **ids = *(void ***)((char *)viewport + VIEWPORT_PICK_DATA);
	if (depth < 1 || !ids || !ids[depth - 1] || !box_is_active(ids[depth - 1]))
		return;

	float in[3] = { a[0], a[1], 0 }, p[3], q[3];
	project(p, viewport, in);
	in[0] = b[0];
	in[1] = b[1];
	project(q, viewport, in);

	/* projected to screen pixels, origin top left like touches */
	game_target t;
	t.x0 = p[0] < q[0] ? p[0] : q[0];
	t.x1 = p[0] < q[0] ? q[0] : p[0];
	t.y0 = p[1] < q[1] ? p[1] : q[1];
	t.y1 = p[1] < q[1] ? q[1] : p[1];
	if (dump_targets)
		plat_log("target %.0f,%.0f - %.0f,%.0f\n", t.x0, t.y0, t.x1, t.y1);

	float cx = (t.x0 + t.x1) / 2, cy = (t.y0 + t.y1) / 2;
	if (!(t.x1 - t.x0 >= 8 && t.y1 - t.y0 >= 8)) /* collapsed, or not a number */
		return;
	if (cx < 0 || cy < 0 || cx >= SCREEN_W || cy >= SCREEN_H)
		return;
	game_target *list = targets[collecting];
	int n = target_count[collecting];
	for (int i = 0; i < n; i++)
		if (fabsf((list[i].x0 + list[i].x1) / 2 - cx) < 4 && fabsf((list[i].y0 + list[i].y1) / 2 - cy) < 4)
			return;
	if (n < GAME_MAX_TARGETS) {
		list[n] = t;
		target_count[collecting] = n + 1;
	}
}

/* QiViewport::pickRect(int, const QiVec2 &, const QiVec2 &, float), as the
 * game has it: the rectangle grown by a margin, tested as triangles. */
static SFP int pick_rect(void *viewport, int id, const float *a, const float *b, float margin) {
	float v4[3] = { a[0] - margin, a[1] - margin, 0 };
	float v5[3] = { b[0] + margin, b[1] + margin, 0 };
	float v6[3] = { b[0] + margin, a[1] - margin, 0 };
	float v7[3] = { a[0] - margin, b[1] + margin, 0 };

	note_target(viewport, a, b);
	return pick_tri(viewport, id, v4, v6, v5) || pick_tri(viewport, id, v5, v7, v4) ||
	       pick_tri(viewport, id, v4, v5, v6) || pick_tri(viewport, id, v5, v4, v7);
}

static int settled;

void game_hooks_end_frame(void) {
	/* Are this frame's targets where the previous frame's were, as opposed
	 * to sliding or bouncing into place? */
	const game_target *a = targets[collecting], *b = targets[!collecting];
	int n = target_count[collecting];
	settled = n == target_count[!collecting];
	for (int i = 0; settled && i < n; i++)
		if (fabsf(a[i].x0 - b[i].x0) > 3 || fabsf(a[i].y0 - b[i].y0) > 3 || fabsf(a[i].x1 - b[i].x1) > 3 || fabsf(a[i].y1 - b[i].y1) > 3)
			settled = 0;

	collecting = !collecting;
	target_count[collecting] = 0;
}

int game_hooks_targets_settled(void) { return settled; }

int game_hooks_targets(const game_target **list) {
	*list = targets[!collecting];
	return target_count[!collecting];
}

static int matches(uintptr_t addr, const uint32_t *code, size_t size) {
	return addr && !(addr & 3) && !memcmp((void *)addr, code, size);
}

static int install_targets(void) {
	static const uint32_t rect_code[] = { 0xed925a01, 0xed936a01, 0xedd26a00 };
	static const uint32_t tri_code[] = { 0xe92d4030, 0xed2d8b04 };
	static const uint32_t project_code[] = { 0xe2813088, 0xed927a01 };
	static const uint32_t active_code[] = { 0xe92d4010, 0xe1a04000, 0xe5d000cc, 0xe3500000 };
	static const uint32_t push_code[] = { 0xe92d41f0, 0xe59030e4, 0xe59050e0 };
	uintptr_t rect = plat_so_symbol("_ZN10QiViewport8pickRectEiRK6QiVec2S2_f");
	uintptr_t tri = plat_so_symbol("_ZN10QiViewport7pickTriEiRK6QiVec3S2_S2_");
	uintptr_t proj = plat_so_symbol("_ZNK10QiViewport7projectERK6QiVec3");
	uintptr_t push = plat_so_symbol("_ZN10QiViewport8pickPushEi");
	uintptr_t modal = plat_so_symbol("_Z15isAnythingModalv");
	/* the "is this box active" helper has no name; it follows this one */
	uintptr_t active = modal ? modal + 0x54 : 0;

	if (!matches(rect, rect_code, sizeof(rect_code)) || !matches(tri, tri_code, sizeof(tri_code)) ||
	    !matches(proj, project_code, sizeof(project_code)) || !matches(active, active_code, sizeof(active_code)) ||
	    !matches(push, push_code, sizeof(push_code)))
		return 0;
	pick_tri = (void *)tri;
	project = (void *)proj;
	box_is_active = (void *)active;
	plat_so_hook(rect, (uintptr_t)&pick_rect);
	return 1;
}

int game_hooks_install(void) {
	/* ldr r0, [r0, #24]; mov r2, #1; b Debug::log */
	static const uint32_t log_code[] = { 0xe5900018, 0xe3a02001 };
	/* Game::setState: push {r4,r5,r6,lr}; mov r5, r1; ldr r1, [r0, #0x500] */
	static const uint32_t state_code[] = { 0xe92d4070, 0xe1a05001, 0xe5901500 };
	uintptr_t log_i = plat_so_symbol("_ZN4Game4logIEPKc");
	uintptr_t set_state = plat_so_symbol("_ZN4Game8setStateENS_5StateE");
	uintptr_t log = plat_so_symbol("_ZN5Debug3logEPKci");

	if (!log_i || !set_state || !log || ((log_i | set_state) & 3) ||
	    memcmp((void *)log_i, log_code, sizeof(log_code)) ||
	    memcmp((void *)set_state, state_code, sizeof(state_code))) {
		plat_log("controls: unknown game build, cannot tell menus from levels\n");
		return 0;
	}
	debug_log = (void *)log;
	plat_so_hook(log_i, (uintptr_t)&log_info);
	dump_targets = getenv("GS_TARGET_LOG") != NULL;
	if (!install_targets())
		plat_log("controls: unknown game build, the d-pad cannot find the menu options\n");
	return 1;
}
