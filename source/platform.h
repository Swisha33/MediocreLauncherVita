/*
 * platform.h -- the small surface the shared Android shims need from the
 * machine they run on.  Implemented by source/vita/ for the real thing and by
 * host/ for the qemu test harness.
 */
#ifndef GS_PLATFORM_H
#define GS_PLATFORM_H

#include <stdint.h>
#include <stddef.h>

/* The game is built for armeabi-v7a, which passes floats in core registers. */
#define SFP __attribute__((pcs("aapcs")))

#define SCREEN_W 960
#define SCREEN_H 544

/* Real fingers use ids 0..PLAT_MAX_FINGERS-1; the rest are for the touches
 * the shim synthesises from buttons. */
#define PLAT_MAX_FINGERS 4
#define PLAT_MAX_TOUCH 10

enum {
	PLAT_BTN_BACK = 1 << 0, /* Android BACK: pause / leave a menu */
	PLAT_BTN_MENU = 1 << 1, /* Android MENU */
	/* These press the game's own on-screen buttons, see android_shim.c */
	PLAT_BTN_JUMP = 1 << 2,
	PLAT_BTN_CANE = 1 << 3,
	PLAT_BTN_ITEM_LEFT = 1 << 4,
	PLAT_BTN_ITEM_RIGHT = 1 << 5,
	PLAT_BTN_RESTART = 1 << 6,
	/* Clicks under the menu pointer when it is showing, jumps otherwise */
	PLAT_BTN_CONFIRM = 1 << 7,
	/* Move the menu pointer */
	PLAT_BTN_UP = 1 << 8,
	PLAT_BTN_DOWN = 1 << 9,
	PLAT_BTN_LEFT = 1 << 10,
	PLAT_BTN_RIGHT = 1 << 11,
	/* Back in a menu, the left item button while playing */
	PLAT_BTN_CANCEL = 1 << 12,
};

typedef struct {
	int id;
	float x, y; /* in SCREEN_W x SCREEN_H pixels */
} plat_touch;

typedef struct {
	int num_touch;
	plat_touch touch[PLAT_MAX_TOUCH];
	uint32_t buttons;
	float stick_x, stick_y; /* -1..1, right and down positive; also moves the pointer */
	int quit;
} plat_input;

void plat_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void plat_fatal(const char *fmt, ...) __attribute__((format(printf, 1, 2), noreturn));
/* Leave the game and show the list of games again */
void plat_return_to_launcher(void) __attribute__((noreturn));

void plat_poll_input(plat_input *in);
uint64_t plat_time_us(void);
void plat_sleep_us(unsigned us);

/* Display */
void plat_gl_init(void);
void plat_gl_swap(void);
/* Draws the menu pointer over the finished frame, at screen pixels, with a
 * ring of focus_radius around it if that is not 0. */
void pointer_draw(float x, float y, float focus_radius);
/* The same plain drawing for the launcher's own screen: start a frame
 * cleared to a colour, then rectangles and 8x8 text in screen pixels. */
void overlay_begin(float r, float g, float b);
void overlay_rect(float x, float y, float w, float h, float r, float g, float b);
void overlay_text(float x, float y, float scale, const char *text, float r, float g, float b);

/* Audio output: interleaved stereo s16 at AUDIO_RATE, blocks until played. */
#define AUDIO_RATE 44100
#define AUDIO_GRAIN 1024
int plat_audio_open(void);
void plat_audio_write(const int16_t *stereo, int frames);
void plat_audio_close(void);

/* Where the game lives. Both end without a slash. */
const char *plat_data_path(void); /* writable save/config directory */
const char *plat_apk_path(void);  /* the user's APK */

/* The game library: address of an exported symbol (0 if absent), and
 * redirecting an ARM-mode function in it to one of ours. */
uintptr_t plat_so_symbol(const char *name);
void plat_so_hook(uintptr_t addr, uintptr_t dst);

/* Loaded module, for the unwinder. */
void plat_module_exidx(uintptr_t *base, int *count);

#endif
