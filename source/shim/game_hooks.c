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
	return 1;
}
