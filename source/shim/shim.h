#ifndef GS_SHIM_H
#define GS_SHIM_H

#include <stdint.h>
#include <stddef.h>
#include "../platform.h"

typedef struct {
	const char *symbol;
	uintptr_t func;
} shim_symbol;

extern const shim_symbol shim_symbols[];
extern const int shim_symbols_count;

/* gl table lives per platform: vitaGL on the Vita, a recorder on the host */
extern const shim_symbol gl_symbols[];
extern const int gl_symbols_count;

/* apk.c */
int apk_open(const char *path);
/* Finds a stored (uncompressed) entry; returns 0 and fills offset/length. */
int apk_find(const char *name, uint32_t *offset, uint32_t *length);
/* Reads and, if needed, inflates an entry. Caller frees. */
void *apk_read(const char *name, uint32_t *length);
int apk_fd(void); /* a fresh read-only descriptor on the APK */

/* apk.c, continued: the archive's entries by index, NULL past the end */
const char *apk_entry_name(int index, uint32_t *length);

/* games.c: what is known about each game */
/* How the buttons reach a game */
enum {
	CONTROLS_POINTER, /* unknown game: a pointer that taps */
	CONTROLS_GRANNY,  /* Granny Smith: touches on its on-screen buttons, pointer in menus */
	CONTROLS_KEYS,    /* the game handles a gamepad itself: Android key events */
};
typedef struct {
	const char *lib;      /* file name of its library, e.g. libgrannysmith.so */
	const char *title;
	const char *save_dir; /* folder under the data root for its saves */
	int controls;         /* one of CONTROLS_* */
} game_profile;
/* Never fails: an unknown library gets a profile made up from its name. */
const game_profile *game_identify(const char *lib_file_name, int *known);

/* launcher.c: finding the games and letting the user pick one */
typedef struct {
	char path[300];  /* the APK */
	char lib[128];   /* the library's entry name inside it */
	char title[64];
	char save_dir[64];
	int known;
	int controls;
} launcher_game;
int launcher_scan(const char *dir, launcher_game *games, int max);
int launcher_choose(const launcher_game *games, int count); /* index, or -1 to quit */

/* android_shim.c */
/* uses_game_activity: the library carries GameActivity's glue instead of
 * NativeActivity's (it exports GameActivity_onCreate) */
void android_run(void (*android_main)(void *app), int uses_game_activity);
void android_request_quit(void);

/* game_hooks.c: install once the library is loaded and relocated; returns
 * whether game_hooks_in_level() will work */
int game_hooks_install(int granny_state);
/* Does Not Commute: have its premium features on from the first frame */
void game_hooks_unlock_commute(void);
int game_hooks_in_level(void);
/* Screen rectangles of what could be tapped in the last finished frame. */
#define GAME_MAX_TARGETS 48
typedef struct {
	float x0, y0, x1, y1;
} game_target;
int game_hooks_targets(const game_target **list);
int game_hooks_targets_settled(void); /* they have stopped moving */
void game_hooks_end_frame(void);
/* How the buttons behave: with Granny Smith's on-screen buttons or as a plain
 * pointer, and whether game_hooks_in_level() works. */
void controls_setup(int controls, int know_state);

/* opensles_shim.c */
void audio_shim_pause(int paused);

/* jni_shim.c */
extern void *jni_vm_ptr;  /* JavaVM* */
extern void *jni_env_ptr; /* JNIEnv* */

/* gl_shim.c: resolves the #ifdef VERTEX/FRAGMENT split the game relies on */
char *gl_shim_flatten_shader(int count, const char *const *strings, const int *lengths);
const char *gl_shim_extensions(void);

#endif
