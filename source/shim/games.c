/*
 * games.c -- the games this launcher knows, by the name of their library.
 *
 * Anything else that turns up in an APK is still offered, with generic
 * controls, since the studio's games share an engine; whether it then runs
 * depends on what it needs from the system.
 */
#include <stdio.h>
#include <string.h>

#include "shim.h"

static const game_profile known_games[] = {
	{ "libgrannysmith.so", "Granny Smith", "grannysmith", CONTROLS_GRANNY },
	{ "libcommute.so", "Does Not Commute", "commute", CONTROLS_KEYS },
	{ "libsprinkle.so", "Sprinkle", "sprinkle", CONTROLS_KEYS },
	{ "libsprinkle2.so", "Sprinkle Islands", "sprinkle2", CONTROLS_KEYS },
};

const game_profile *game_identify(const char *lib, int *known) {
	static game_profile other;
	static char name[64];

	for (unsigned i = 0; i < sizeof(known_games) / sizeof(known_games[0]); i++) {
		if (!strcmp(lib, known_games[i].lib)) {
			*known = 1;
			return &known_games[i];
		}
	}

	/* libfoo.so -> foo */
	snprintf(name, sizeof(name), "%s", strncmp(lib, "lib", 3) ? lib : lib + 3);
	char *dot = strrchr(name, '.');
	if (dot)
		*dot = 0;
	other.lib = lib;
	other.title = name;
	other.save_dir = name;
	other.controls = CONTROLS_POINTER;
	*known = 0;
	return &other;
}
