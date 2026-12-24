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
 * If the library does not look as expected (two builds are known, see the
 * README) nothing is touched, and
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
static int (*anything_modal)(void);
static void ***modal_boxes_slot; /* where the game keeps the address of its five modal boxes */
#define BOX_ENABLED 204
#define MODAL_BOXES 5

/* Enabled, and not behind a modal box. */
static int box_is_active(void *box) {
	if (!*((uint8_t *)box + BOX_ENABLED))
		return 0;
	if (!anything_modal())
		return 1;
	void **modal = *modal_boxes_slot;
	for (int i = 0; i < MODAL_BOXES; i++)
		if (modal[i] == box)
			return 1;
	return 0;
}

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

/*
 * Does Not Commute keeps "premium" (checkpoints) in its save and only sets it
 * from a purchase, which needs the shop on the Java side.  There is no shop
 * here, so it is set once the game has its player: gGame->player.
 */
#define COMMUTE_PLAYER 0x24
static void **commute_game;
static void (*commute_set_premium)(void *player, int on);

static void unlock_premium(void) {
	void *game = commute_game ? *commute_game : NULL;
	void *player = game ? *(void **)((uint8_t *)game + COMMUTE_PLAYER) : NULL;
	if (!player)
		return;
	commute_set_premium(player, 1);
	commute_game = NULL;
	plat_log("premium features switched on\n");
}

void game_hooks_unlock_commute(void) {
	uintptr_t game = plat_so_symbol("gGame"), set = plat_so_symbol("_ZN6Player10setPremiumEb");
	if (game && set) {
		commute_game = (void **)game;
		commute_set_premium = (void *)set;
	}
}

void game_hooks_end_frame(void) {
	if (commute_game)
		unlock_premium();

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

static int is_arm_code(uintptr_t addr) { return addr && !(addr & 3); }

/* Whether one of the first few instructions at addr is the given one. */
static int has_instruction(uintptr_t addr, uint32_t instruction) {
	for (int i = 0; is_arm_code(addr) && i < 6; i++)
		if (((const uint32_t *)addr)[i] == instruction)
			return 1;
	return 0;
}

static int install_targets(void) {
	uintptr_t rect = plat_so_symbol("_ZN10QiViewport8pickRectEiRK6QiVec2S2_f");
	uintptr_t tri = plat_so_symbol("_ZN10QiViewport7pickTriEiRK6QiVec3S2_S2_");
	uintptr_t proj = plat_so_symbol("_ZNK10QiViewport7projectERK6QiVec3");
	uintptr_t push = plat_so_symbol("_ZN10QiViewport8pickPushEi");
	uintptr_t modal = plat_so_symbol("_Z15isAnythingModalv");
	uintptr_t enable = plat_so_symbol("_ZN6GuiBox10setEnabledEb");
	const uint32_t *code = (const uint32_t *)modal;

	/* The layouts relied on, as the game's own code shows them:
	 *   pickPush        ldr r3, [r0, #228]; ldr r5, [r0, #224]   the id array
	 *   setEnabled      strb r1, [r0, #204]
	 *   isAnythingModal ldr r3, [pc, #n]; ldr r3, [pc, r3]       the modal boxes */
	if (!is_arm_code(rect) || !is_arm_code(tri) || !is_arm_code(proj) ||
	    !has_instruction(push, 0xe59030e4) || !has_instruction(push, 0xe59050e0) ||
	    !is_arm_code(enable) || *(const uint32_t *)enable != 0xe5c010cc ||
	    !is_arm_code(modal) || (code[0] & 0xfffff000) != 0xe59f3000 || code[1] != 0xe79f3003)
		return 0;
	uint32_t literal = *(const uint32_t *)(modal + 8 + (code[0] & 0xfff));
	modal_boxes_slot = (void ***)(modal + 4 + 8 + literal);
	anything_modal = (void *)modal;
	pick_tri = (void *)tri;
	project = (void *)proj;
	plat_so_hook(rect, (uintptr_t)&pick_rect);
	return 1;
}

static int install_state(void) {
	/* ldr r0, [r0, #24]; mov r2, #1; b Debug::log */
	static const uint32_t log_code[] = { 0xe5900018, 0xe3a02001 };
	uintptr_t log_i = plat_so_symbol("_ZN4Game4logIEPKc");
	uintptr_t set_state = plat_so_symbol("_ZN4Game8setStateENS_5StateE");
	uintptr_t log = plat_so_symbol("_ZN5Debug3logEPKci");

	/* Game::setState has to read the state where we do: ldr r1, [r0, #0x500] */
	if (!is_arm_code(log_i) || !log || memcmp((void *)log_i, log_code, sizeof(log_code)) ||
	    !has_instruction(set_state, 0xe5901500))
		return 0;
	debug_log = (void *)log;
	plat_so_hook(log_i, (uintptr_t)&log_info);
	return 1;
}

/* granny_state: the game is Granny Smith, whose state numbers are known.
 * The tappable areas come from the engine and are looked for in any game.
 * Returns whether game_hooks_in_level() will work. */
int game_hooks_install(int granny_state) {
	int state = granny_state && install_state();

	dump_targets = getenv("GS_TARGET_LOG") != NULL;
	if (granny_state && !state)
		plat_log("controls: unknown game build, cannot tell menus from levels\n");
	if (!install_targets())
		plat_log("controls: the d-pad cannot find this game's menu options, use the left stick\n");
	return state;
}
