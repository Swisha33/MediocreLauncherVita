/*
 * launcher.c -- finds the APKs in the data folder, works out which game each
 * one is from the library it carries, and shows a list to pick from.
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "shim.h"

#define LIB_DIR "lib/armeabi-v7a/"

/* The library to run: a known game's if there is one, else the biggest. */
static int find_library(launcher_game *game) {
	uint32_t size, best_size = 0;
	const char *name;
	int found = 0;

	for (int i = 0; (name = apk_entry_name(i, &size)); i++) {
		size_t n = strlen(name);
		int known;
		if (strncmp(name, LIB_DIR, strlen(LIB_DIR)) || n < 4 || strcmp(name + n - 3, ".so"))
			continue;
		const game_profile *p = game_identify(name + strlen(LIB_DIR), &known);
		if (found && !(known && !game->known) && !(!known && !game->known && size > best_size))
			continue;
		snprintf(game->lib, sizeof(game->lib), "%s", name);
		snprintf(game->title, sizeof(game->title), "%s", p->title);
		snprintf(game->save_dir, sizeof(game->save_dir), "%s", p->save_dir);
		game->known = known;
		game->controls = p->controls;
		best_size = size;
		found = 1;
	}
	return found;
}

static int by_title(const void *a, const void *b) {
	const launcher_game *x = a, *y = b;
	if (x->known != y->known)
		return y->known - x->known;
	int c = strcasecmp(x->title, y->title);
	return c ? c : strcasecmp(x->path, y->path);
}

int launcher_scan(const char *dir, launcher_game *games, int max) {
	DIR *d = opendir(dir);
	struct dirent *ent;
	int count = 0;

	if (!d)
		return 0;
	while (count < max && (ent = readdir(d))) {
		size_t n = strlen(ent->d_name);
		launcher_game *g = &games[count];
		if (n < 5 || strcasecmp(ent->d_name + n - 4, ".apk"))
			continue;
		memset(g, 0, sizeof(*g));
		snprintf(g->path, sizeof(g->path), "%s/%s", dir, ent->d_name);
		if (apk_open(g->path) < 0) {
			plat_log("launcher: %s is not a readable APK\n", ent->d_name);
			continue;
		}
		if (!find_library(g)) {
			plat_log("launcher: %s has no ARMv7 library\n", ent->d_name);
			continue;
		}
		plat_log("launcher: %s is %s (%s)%s\n", ent->d_name, g->title, g->lib, g->known ? "" : ", not a known game");
		count++;
	}
	closedir(d);
	qsort(games, count, sizeof(*games), by_title);
	return count;
}

/* ---- the list ----------------------------------------------------------- */

#define ROW_H 76
#define ROWS_Y 120
#define ROWS_SHOWN 5

static const char *file_name(const char *path) {
	const char *slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

static void draw(const launcher_game *games, int count, int selected, int first) {
	overlay_begin(0.11f, 0.13f, 0.17f);
	overlay_text(48, 40, 4, "Choose a game", 0.91f, 0.93f, 0.94f);

	for (int i = first; i < count && i < first + ROWS_SHOWN; i++) {
		float y = ROWS_Y + (i - first) * ROW_H;
		char line[96];
		if (i == selected)
			overlay_rect(32, y, SCREEN_W - 64, ROW_H - 8, 0.59f, 0.78f, 0.27f);
		float c = i == selected ? 0.08f : 0.91f, sub = i == selected ? 0.2f : 0.6f;
		overlay_text(56, y + 10, 3, games[i].title, c, c, c);
		snprintf(line, sizeof(line), "%.60s%s", file_name(games[i].path), games[i].known ? "" : "  (untested)");
		overlay_text(56, y + 42, 2, line, sub, sub, sub);
	}
	if (first > 0)
		overlay_text(SCREEN_W - 80, ROWS_Y - 24, 2, "more", 0.6f, 0.6f, 0.6f);
	if (first + ROWS_SHOWN < count)
		overlay_text(SCREEN_W - 80, ROWS_Y + ROWS_SHOWN * ROW_H, 2, "more", 0.6f, 0.6f, 0.6f);
	overlay_text(48, SCREEN_H - 36, 2, "D-pad: select    Cross: start    Circle: quit", 0.6f, 0.6f, 0.6f);
#ifdef BUILD_NUMBER
	char build[24];
	snprintf(build, sizeof(build), "build %d", BUILD_NUMBER);
	overlay_text(SCREEN_W - 48 - 16 * (float)strlen(build), SCREEN_H - 36, 2, build, 0.4f, 0.4f, 0.4f);
#endif
}

int launcher_choose(const launcher_game *games, int count) {
	uint32_t last = ~0u; /* whatever is held when the list comes up does not count */
	int selected = 0, first = 0, touched = -1, chosen = -2;

	if (count == 1)
		return 0;
	plat_gl_init();
	while (chosen == -2) {
		plat_input in;
		memset(&in, 0, sizeof(in));
		plat_poll_input(&in);
		uint32_t pressed = in.buttons & ~last;
		last = in.buttons;

		if (in.quit || (pressed & (PLAT_BTN_CANCEL | PLAT_BTN_BACK)))
			chosen = -1;
		if (pressed & PLAT_BTN_UP)
			selected = (selected + count - 1) % count;
		if (pressed & PLAT_BTN_DOWN)
			selected = (selected + 1) % count;
		if (pressed & PLAT_BTN_CONFIRM)
			chosen = selected;

		/* a tap on a row starts it when the finger lifts */
		if (in.num_touch) {
			int row = ((int)in.touch[0].y - ROWS_Y) / ROW_H;
			touched = in.touch[0].y >= ROWS_Y && row < ROWS_SHOWN && first + row < count ? first + row : -1;
			if (touched >= 0)
				selected = touched;
		} else if (touched >= 0) {
			chosen = touched;
		}

		if (selected < first)
			first = selected;
		if (selected >= first + ROWS_SHOWN)
			first = selected - ROWS_SHOWN + 1;
		draw(games, count, selected, first);
		plat_gl_swap();
	}

	/* let go of everything first, so the game does not see the press */
	for (int i = 0; i < 120; i++) {
		plat_input in;
		memset(&in, 0, sizeof(in));
		plat_poll_input(&in);
		if (!in.buttons && !in.num_touch)
			break;
		draw(games, count, selected, first);
		plat_gl_swap();
	}
	return chosen;
}
