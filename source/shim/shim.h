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

/* android_shim.c */
void android_run(void (*android_main)(void *app));
void android_request_quit(void);

/* game_hooks.c: install once the library is loaded and relocated; returns
 * whether game_hooks_in_level() will work */
int game_hooks_install(void);
int game_hooks_in_level(void);
/* Screen rectangles of what could be tapped in the last finished frame. */
#define GAME_MAX_TARGETS 48
typedef struct {
	float x0, y0, x1, y1;
} game_target;
int game_hooks_targets(const game_target **list);
int game_hooks_targets_settled(void); /* they have stopped moving */
void game_hooks_end_frame(void);
void controls_know_state(int known);

/* opensles_shim.c */
void audio_shim_pause(int paused);

/* jni_shim.c */
extern void *jni_vm_ptr;  /* JavaVM* */
extern void *jni_env_ptr; /* JNIEnv* */

/* gl_shim.c: resolves the #ifdef VERTEX/FRAGMENT split the game relies on */
char *gl_shim_flatten_shader(int count, const char *const *strings, const int *lengths);
const char *gl_shim_extensions(void);

#endif
