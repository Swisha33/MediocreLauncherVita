/*
 * android_shim.c -- stands in for NativeActivity and its glue.
 *
 * The game's android_main() is called directly with an android_app we fill
 * in ourselves.  Its main loop only ever talks to the outside through
 * ALooper_pollAll() and the poll sources that returns, so lifecycle commands
 * and input are delivered by handing back our own sources.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "shim.h"

/* ---- structures the game reads (32-bit NDK layouts) --------------------- */

typedef struct {
	void *callbacks;
	void *vm;
	void *env;
	void *clazz;
	const char *internalDataPath;
	const char *externalDataPath;
	int32_t sdkVersion;
	void *instance;
	void *assetManager;
} native_activity;

struct android_app;

typedef struct poll_source {
	int32_t id;
	struct android_app *app;
	void (*process)(struct android_app *app, struct poll_source *source);
} poll_source;

typedef struct android_app {
	void *userData;
	void (*onAppCmd)(struct android_app *app, int32_t cmd);
	int32_t (*onInputEvent)(struct android_app *app, void *event);
	native_activity *activity;
	void *config;
	void *savedState;
	uint32_t savedStateSize;
	void *looper;
	void *inputQueue;
	void *window;
	int32_t contentRect[4];
	int32_t activityState;
	int32_t destroyRequested;
	uint8_t glue_private[512]; /* mutex, pipe, thread... unused here */
} android_app;

_Static_assert(offsetof(android_app, window) == 36, "android_app layout");
_Static_assert(offsetof(android_app, destroyRequested) == 60, "android_app layout");

enum {
	APP_CMD_INPUT_CHANGED,
	APP_CMD_INIT_WINDOW,
	APP_CMD_TERM_WINDOW,
	APP_CMD_WINDOW_RESIZED,
	APP_CMD_WINDOW_REDRAW_NEEDED,
	APP_CMD_CONTENT_RECT_CHANGED,
	APP_CMD_GAINED_FOCUS,
	APP_CMD_LOST_FOCUS,
	APP_CMD_CONFIG_CHANGED,
	APP_CMD_LOW_MEMORY,
	APP_CMD_START,
	APP_CMD_RESUME,
	APP_CMD_SAVE_STATE,
	APP_CMD_PAUSE,
	APP_CMD_STOP,
	APP_CMD_DESTROY,
};

#define LOOPER_ID_MAIN 1
#define LOOPER_ID_INPUT 2
#define ALOOPER_POLL_TIMEOUT (-3)

#define AINPUT_EVENT_TYPE_KEY 1
#define AINPUT_EVENT_TYPE_MOTION 2
#define AINPUT_SOURCE_KEYBOARD 0x101
#define AINPUT_SOURCE_TOUCHSCREEN 0x1002

#define AMOTION_ACTION_DOWN 0
#define AMOTION_ACTION_UP 1
#define AMOTION_ACTION_MOVE 2
#define AMOTION_ACTION_POINTER_DOWN 5
#define AMOTION_ACTION_POINTER_UP 6

typedef struct {
	int32_t type;
	int32_t source;
	int32_t action;
	int32_t keycode;
	int32_t num_pointers;
	plat_touch pointers[PLAT_MAX_TOUCH];
} input_event;

/* ---- state -------------------------------------------------------------- */

static android_app app;
static native_activity activity;
static int fake_window, fake_looper, fake_queue, fake_config, fake_assets;

#define CMD_QUEUE 16
static int32_t cmd_queue[CMD_QUEUE];
static int cmd_head, cmd_tail;

#define EVENT_QUEUE 64
static input_event event_queue[EVENT_QUEUE];
static int event_head, event_tail;

static plat_input last_input;
static int polled_this_frame;

static void push_cmd(int32_t cmd) {
	cmd_queue[cmd_tail++ % CMD_QUEUE] = cmd;
}

static input_event *push_event(void) {
	if (event_tail - event_head >= EVENT_QUEUE)
		event_head++;
	input_event *e = &event_queue[event_tail++ % EVENT_QUEUE];
	memset(e, 0, sizeof(*e));
	return e;
}

void android_request_quit(void) {
	app.destroyRequested = 1;
}

/* ---- input -------------------------------------------------------------- */

static int find_touch(const plat_touch *list, int n, int id) {
	for (int i = 0; i < n; i++)
		if (list[i].id == id)
			return i;
	return -1;
}

static void motion_event(int action, int index, const plat_touch *list, int n) {
	input_event *e = push_event();
	e->type = AINPUT_EVENT_TYPE_MOTION;
	e->source = AINPUT_SOURCE_TOUCHSCREEN;
	e->action = action | (index << 8);
	e->num_pointers = n;
	memcpy(e->pointers, list, n * sizeof(*list));
}

static void key_event(int keycode, int down) {
	input_event *e = push_event();
	e->type = AINPUT_EVENT_TYPE_KEY;
	e->source = AINPUT_SOURCE_KEYBOARD;
	e->action = down ? 0 : 1;
	e->keycode = keycode;
}

/*
 * Buttons are turned into touches on the game's own on-screen controls, so
 * they behave exactly like a finger would: they also dismiss the "tap to
 * start" state of a level, and follow whichever control layout is drawn.
 *
 * The HUD is laid out on a 1024x768 canvas scaled to the screen's width and
 * cropped top and bottom, with the buttons at fixed offsets from the visible
 * corners (hud/main.lua): action buttons 130 in and 110 up, item buttons 100
 * in and 260 up, restart 50 in from the top right.
 */
#define HUD_SCALE (SCREEN_W / 1024.0f)
enum { VT_CANE, VT_JUMP, VT_ITEM_LEFT, VT_ITEM_RIGHT, VT_RESTART, VT_POINTER, VT_COUNT };
static const struct {
	float x, y;
} virtual_touch[VT_COUNT] = {
	[VT_CANE] = { 130 * HUD_SCALE, SCREEN_H - 110 * HUD_SCALE },
	[VT_JUMP] = { SCREEN_W - 130 * HUD_SCALE, SCREEN_H - 110 * HUD_SCALE },
	[VT_ITEM_LEFT] = { 100 * HUD_SCALE, SCREEN_H - 260 * HUD_SCALE },
	[VT_ITEM_RIGHT] = { SCREEN_W - 100 * HUD_SCALE, SCREEN_H - 260 * HUD_SCALE },
	[VT_RESTART] = { SCREEN_W - 50 * HUD_SCALE, 50 * HUD_SCALE },
};
_Static_assert(PLAT_MAX_FINGERS + VT_COUNT <= PLAT_MAX_TOUCH, "not enough touch slots");

/*
 * The menus have no notion of focus, only of touches, so there is a pointer
 * and the confirm button puts a finger down under it.  The left stick moves
 * it freely; the d-pad makes it jump to the nearest thing that can be tapped
 * in that direction, which game_hooks.c knows, and that gets a ring drawn
 * around it.
 *
 * The pointer is there whenever a menu is: always outside levels, and in a
 * level for as long as something can be tapped, which means the pause menu.
 * While playing there is no pointer and confirm jumps instead.
 *
 * Should game_hooks.c not recognise the game, none of that is known.  Then
 * the d-pad brings the pointer up and moves it, and it goes away again with
 * the first click or action button.
 */
static struct {
	int has_hud;     /* the game has Granny Smith's on-screen buttons */
	int always_menu; /* a game without them: the pointer is all there is */
	int know_state;
	int in_level;
	int visible;
	int clicking;    /* confirm went down while the pointer was showing (2: and unplaced) */
	int cancel_back; /* cancel went down as "back" rather than as an item */
	int snapped;     /* put on an option by the d-pad: stay with the options */
	int unplaced;    /* waiting for a new menu to settle before going to it */
	int num_targets; /* how many options there were last time */
	float x, y;
	float focus_radius; /* ring around the option under the pointer, or 0 */
	float held;         /* seconds a direction has been held */
	float repeat;       /* seconds until a held direction jumps again */
	uint32_t buttons;   /* as the platform reported them last time */
	uint64_t last_us;
} pointer = { .in_level = 1, .x = SCREEN_W / 2, .y = SCREEN_H / 2 };

void controls_setup(int granny_controls, int know_state) {
	pointer.has_hud = granny_controls;
	if (granny_controls) {
		pointer.know_state = know_state;
	} else {
		/* nothing but menus as far as the buttons are concerned */
		pointer.know_state = 1;
		pointer.always_menu = 1;
		pointer.in_level = 0;
		pointer.visible = 1;
	}
}

/* Where the main button of a screen or dialog tends to be: the option
 * nearest to this gets the pointer when there is no better clue. */
#define HOME_X (SCREEN_W * 0.5f)
#define HOME_Y (SCREEN_H * 0.6f)

#define DIRECTIONS (PLAT_BTN_UP | PLAT_BTN_DOWN | PLAT_BTN_LEFT | PLAT_BTN_RIGHT)

static int target_at(const game_target *t, int n, float x, float y) {
	int best = -1;
	float best_area = 0;
	for (int i = 0; i < n; i++) {
		float area = (t[i].x1 - t[i].x0) * (t[i].y1 - t[i].y0);
		if (x < t[i].x0 || x > t[i].x1 || y < t[i].y0 || y > t[i].y1)
			continue;
		if (best < 0 || area < best_area) {
			best = i;
			best_area = area;
		}
	}
	return best;
}

/* The target to jump to from (x, y) going (dx, dy), or the nearest one of
 * all if both are 0.  Being off to the side counts three times as far. */
static int target_towards(const game_target *t, int n, int from, float x, float y, int dx, int dy) {
	int best = -1;
	float best_score = 0;
	for (int i = 0; i < n; i++) {
		float cx = (t[i].x0 + t[i].x1) / 2 - x, cy = (t[i].y0 + t[i].y1) / 2 - y;
		float along = cx * dx + cy * dy, aside = fabsf(cx * dy) + fabsf(cy * dx);
		float score = along + 3 * aside;
		if (i == from)
			continue;
		if (!dx && !dy)
			score = cx * cx + cy * cy;
		else if (along < 8)
			continue;
		if (best < 0 || score < best_score) {
			best = i;
			best_score = score;
		}
	}
	return best;
}

static void pointer_move(float dx, float dy) {
	pointer.x += dx;
	pointer.y += dy;
	if (pointer.x < 0) pointer.x = 0;
	if (pointer.y < 0) pointer.y = 0;
	if (pointer.x > SCREEN_W - 1) pointer.x = SCREEN_W - 1;
	if (pointer.y > SCREEN_H - 1) pointer.y = SCREEN_H - 1;
}

/* Updates the pointer, settles what the context dependent buttons mean in
 * in->buttons, and returns which virtual touches are down. */
static uint32_t pointer_update(plat_input *in, int real_fingers) {
	uint32_t now = in->buttons, pressed = now & ~pointer.buttons, released = ~now & pointer.buttons;
	uint32_t down = 0;
	uint64_t us = plat_time_us();
	float dt = (us - pointer.last_us) / 1e6f;
	const game_target *targets = NULL;
	int num_targets = 0;

	pointer.last_us = us;
	pointer.buttons = now;
	if (dt > 0.05f)
		dt = 0.05f;

	/* Is the pointer up? */
	if (pointer.know_state) {
		int was_level = pointer.in_level, was_visible = pointer.visible;
		pointer.in_level = pointer.always_menu ? 0 : game_hooks_in_level();
		num_targets = game_hooks_targets(&targets);
		if (pointer.in_level) {
			pointer.visible = num_targets > 0;
			if (pointer.visible && !was_visible) {
				/* the pause menu came up: start on one of its options */
				pointer.unplaced = 1;
				pointer.snapped = 1;
			}
		} else if (real_fingers) {
			pointer.visible = 0; /* someone is using the touchscreen instead */
			pointer.snapped = 0;
		} else if (was_level) {
			pointer.visible = 1;
		} else if (!pointer.visible && ((pressed & (DIRECTIONS | PLAT_BTN_CONFIRM)) || in->stick_x || in->stick_y)) {
			pointer.visible = 1;
			pressed &= ~PLAT_BTN_CONFIRM; /* this press only brought it back */
		}
	} else {
		if (pressed & (PLAT_BTN_JUMP | PLAT_BTN_CANE | PLAT_BTN_RESTART))
			pointer.visible = 0;
		if (pressed & DIRECTIONS)
			pointer.visible = 1;
		if (real_fingers)
			pointer.visible = 0;
	}

	/* A different set of options means a different menu or dialog. */
	if (pointer.snapped && num_targets != pointer.num_targets)
		pointer.unplaced = 1;
	pointer.num_targets = num_targets;

	/* Moving it */
	if (pointer.visible) {
		pointer_move(in->stick_x * 600 * dt, in->stick_y * 600 * dt);
		if (in->stick_x || in->stick_y)
			pointer.snapped = pointer.unplaced = 0;
		if (!(now & DIRECTIONS)) {
			pointer.held = 0;
			if (pointer.snapped && num_targets && !pointer.clicking) {
				/* Stay with the option as it moves, and when the options
				 * change under the pointer pick one of the new ones. */
				int i;
			follow:
				i = pointer.unplaced ? -1 : target_at(targets, num_targets, pointer.x, pointer.y);
				if (i < 0 && game_hooks_targets_settled())
					i = target_towards(targets, num_targets, -1, HOME_X, HOME_Y, 0, 0);
				if (i >= 0) {
					pointer.x = (targets[i].x0 + targets[i].x1) / 2;
					pointer.y = (targets[i].y0 + targets[i].y1) / 2;
					pointer.unplaced = 0;
				}
			}
		} else if (num_targets) {
			/* jump on the press, and again while held */
			pointer.repeat -= dt;
			if ((pressed & DIRECTIONS) || pointer.repeat <= 0) {
				int dx = !!(now & PLAT_BTN_RIGHT) - !!(now & PLAT_BTN_LEFT);
				int dy = !!(now & PLAT_BTN_DOWN) - !!(now & PLAT_BTN_UP);
				int from = target_at(targets, num_targets, pointer.x, pointer.y);
				float x = pointer.x, y = pointer.y;
				if (from >= 0) {
					x = (targets[from].x0 + targets[from].x1) / 2;
					y = (targets[from].y0 + targets[from].y1) / 2;
				}
				int to = target_towards(targets, num_targets, from, x, y, dx, dy);
				if (to < 0) /* nowhere to go: settle on this one, or the nearest */
					to = from >= 0 ? from : target_towards(targets, num_targets, -1, x, y, 0, 0);
				if (to >= 0) {
					pointer.x = (targets[to].x0 + targets[to].x1) / 2;
					pointer.y = (targets[to].y0 + targets[to].y1) / 2;
				}
				pointer.repeat = (pressed & DIRECTIONS) ? 0.35f : 0.15f;
				pointer.snapped = 1;
				pointer.unplaced = 0;
			} else if (pointer.snapped && !pointer.clicking) {
				goto follow;
			}
		} else {
			/* nothing to jump to: a tap nudges, a hold speeds up */
			pointer.snapped = 0;
			float speed = 0.3f + pointer.held * 1.4f;
			if (speed > 1)
				speed = 1;
			pointer_move(speed * 600 * dt * (!!(now & PLAT_BTN_RIGHT) - !!(now & PLAT_BTN_LEFT)),
			             speed * 600 * dt * (!!(now & PLAT_BTN_DOWN) - !!(now & PLAT_BTN_UP)));
			pointer.held += dt;
		}
	}

	pointer.focus_radius = 0;
	if (!pointer.visible)
		pointer.unplaced = 0;
	if (pointer.visible && !pointer.unplaced) {
		int i = target_at(targets, num_targets, pointer.x, pointer.y);
		if (i >= 0) {
			float w = targets[i].x1 - targets[i].x0, h = targets[i].y1 - targets[i].y0;
			float r = (w < h ? w : h) * 0.4f;
			pointer.focus_radius = r < 22 ? 22 : r > 56 ? 56 : r;
		}
	}

	/* Confirm and cancel keep the meaning they had when they went down. */
	if ((pressed & PLAT_BTN_CONFIRM) && pointer.visible)
		pointer.clicking = pointer.unplaced ? 2 : 1;
	if ((now & PLAT_BTN_CONFIRM) && pointer.clicking != 2)
		down |= 1 << (pointer.clicking ? VT_POINTER : VT_JUMP);
	if (released & PLAT_BTN_CONFIRM) {
		if (pointer.clicking && !pointer.know_state)
			pointer.visible = 0;
		pointer.clicking = 0;
	}

	if (pressed & PLAT_BTN_CANCEL)
		pointer.cancel_back = pointer.visible || (pointer.know_state && !pointer.in_level);
	if (now & PLAT_BTN_CANCEL) {
		if (pointer.cancel_back)
			in->buttons |= PLAT_BTN_BACK;
		else
			down |= 1 << VT_ITEM_LEFT;
	}

	if (!pointer.has_hud)
		return down & (1 << VT_POINTER);
	if (now & PLAT_BTN_JUMP) down |= 1 << VT_JUMP;
	if (now & PLAT_BTN_CANE) down |= 1 << VT_CANE;
	if (now & PLAT_BTN_ITEM_LEFT) down |= 1 << VT_ITEM_LEFT;
	if (now & PLAT_BTN_ITEM_RIGHT) down |= 1 << VT_ITEM_RIGHT;
	if (now & PLAT_BTN_RESTART) down |= 1 << VT_RESTART;
	return down;
}

static void pump_platform(void) {
	static const struct {
		uint32_t button;
		int keycode;
	} keys[] = {
		{ PLAT_BTN_BACK, 4 },
		{ PLAT_BTN_MENU, 82 },
	};
	plat_input in;
	plat_touch cur[PLAT_MAX_TOUCH];
	int n;

	memset(&in, 0, sizeof(in));
	plat_poll_input(&in);
	if (in.quit)
		app.destroyRequested = 1;
	if (in.num_touch > PLAT_MAX_FINGERS)
		in.num_touch = PLAT_MAX_FINGERS;
	uint32_t down = pointer_update(&in, in.num_touch);
	for (int i = 0; i < VT_COUNT; i++) {
		if (down & (1 << i)) {
			plat_touch *t = &in.touch[in.num_touch++];
			t->id = PLAT_MAX_FINGERS + i;
			t->x = i == VT_POINTER ? pointer.x : virtual_touch[i].x;
			t->y = i == VT_POINTER ? pointer.y : virtual_touch[i].y;
		}
	}

	/* Fingers that went away */
	n = last_input.num_touch;
	memcpy(cur, last_input.touch, sizeof(cur));
	for (int i = n - 1; i >= 0; i--) {
		if (find_touch(in.touch, in.num_touch, cur[i].id) >= 0)
			continue;
		motion_event(n == 1 ? AMOTION_ACTION_UP : AMOTION_ACTION_POINTER_UP, i, cur, n);
		memmove(&cur[i], &cur[i + 1], (n - i - 1) * sizeof(cur[0]));
		n--;
	}

	/* Fingers still down, at their new positions */
	int moved = 0;
	for (int i = 0; i < n; i++) {
		int j = find_touch(in.touch, in.num_touch, cur[i].id);
		if (cur[i].x != in.touch[j].x || cur[i].y != in.touch[j].y)
			moved = 1;
		cur[i] = in.touch[j];
	}
	if (moved)
		motion_event(AMOTION_ACTION_MOVE, 0, cur, n);

	/* New fingers */
	for (int i = 0; i < in.num_touch && n < PLAT_MAX_TOUCH; i++) {
		if (find_touch(cur, n, in.touch[i].id) >= 0)
			continue;
		cur[n++] = in.touch[i];
		motion_event(n == 1 ? AMOTION_ACTION_DOWN : AMOTION_ACTION_POINTER_DOWN, n - 1, cur, n);
	}

	for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		uint32_t was = last_input.buttons & keys[i].button, is = in.buttons & keys[i].button;
		if (was != is)
			key_event(keys[i].keycode, is != 0);
	}

	last_input.buttons = in.buttons;
	last_input.num_touch = n;
	memcpy(last_input.touch, cur, sizeof(cur));
}

int32_t AInputEvent_getType(const input_event *e) { return e->type; }
int32_t AInputEvent_getSource(const input_event *e) { return e->source; }
int32_t AKeyEvent_getAction(const input_event *e) { return e->action; }
int32_t AKeyEvent_getKeyCode(const input_event *e) { return e->keycode; }
int32_t AMotionEvent_getAction(const input_event *e) { return e->action; }
uint32_t AMotionEvent_getPointerCount(const input_event *e) { return e->num_pointers; }
int32_t AMotionEvent_getPointerId(const input_event *e, uint32_t i) { return i < (uint32_t)e->num_pointers ? e->pointers[i].id : 0; }
SFP float AMotionEvent_getX(const input_event *e, uint32_t i) { return i < (uint32_t)e->num_pointers ? e->pointers[i].x : 0; }
SFP float AMotionEvent_getY(const input_event *e, uint32_t i) { return i < (uint32_t)e->num_pointers ? e->pointers[i].y : 0; }

/* The glue normally owns these; the game never calls them with our sources. */
void AInputQueue_attachLooper(void *q, void *l, int id, void *cb, void *data) { (void)q; (void)l; (void)id; (void)cb; (void)data; }
void AInputQueue_detachLooper(void *q) { (void)q; }
int32_t AInputQueue_getEvent(void *q, void **out) { (void)q; (void)out; return -1; }
int32_t AInputQueue_preDispatchEvent(void *q, void *e) { (void)q; (void)e; return 0; }
void AInputQueue_finishEvent(void *q, void *e, int handled) { (void)q; (void)e; (void)handled; }

/* ---- looper ------------------------------------------------------------- */

static void process_cmd(android_app *a, poll_source *src) {
	(void)src;
	if (cmd_head == cmd_tail)
		return;
	int32_t cmd = cmd_queue[cmd_head++ % CMD_QUEUE];

	switch (cmd) {
	case APP_CMD_INIT_WINDOW:
		a->window = &fake_window;
		break;
	case APP_CMD_INPUT_CHANGED:
		a->inputQueue = &fake_queue;
		break;
	case APP_CMD_RESUME:
	case APP_CMD_START:
	case APP_CMD_PAUSE:
	case APP_CMD_STOP:
		a->activityState = cmd;
		break;
	}
	if (a->onAppCmd)
		a->onAppCmd(a, cmd);
	if (cmd == APP_CMD_TERM_WINDOW)
		a->window = NULL;
}

static void process_input(android_app *a, poll_source *src) {
	(void)src;
	while (event_head != event_tail) {
		input_event *e = &event_queue[event_head++ % EVENT_QUEUE];
		if (a->onInputEvent)
			a->onInputEvent(a, e);
	}
}

static poll_source cmd_source = { LOOPER_ID_MAIN, &app, process_cmd };
static poll_source input_source = { LOOPER_ID_INPUT, &app, process_input };

void *ALooper_prepare(int opts) { (void)opts; return &fake_looper; }
int ALooper_addFd(void *l, int fd, int ident, int events, void *cb, void *data) { (void)l; (void)fd; (void)ident; (void)events; (void)cb; (void)data; return 1; }

int ALooper_pollAll(int timeout_ms, int *out_fd, int *out_events, void **out_data) {
	for (;;) {
		if (!polled_this_frame) {
			polled_this_frame = 1;
			pump_platform();
		}
		if (out_fd)
			*out_fd = -1;
		if (out_events)
			*out_events = 0;
		if (cmd_head != cmd_tail) {
			if (out_data)
				*out_data = &cmd_source;
			return LOOPER_ID_MAIN;
		}
		if (event_head != event_tail) {
			if (out_data)
				*out_data = &input_source;
			return LOOPER_ID_INPUT;
		}
		polled_this_frame = 0;
		if (timeout_ms >= 0 || app.destroyRequested) {
			if (out_data)
				*out_data = NULL;
			if (app.destroyRequested && timeout_ms < 0) {
				/* Let the loop observe destroyRequested. */
				if (out_data)
					*out_data = &cmd_source;
				return LOOPER_ID_MAIN;
			}
			return ALOOPER_POLL_TIMEOUT;
		}
		/* The game is idle (no window/focus) and waits for something to happen. */
		plat_sleep_us(10000);
	}
}

/* ---- assets ------------------------------------------------------------- */

typedef struct {
	uint32_t offset, length;
} asset;

void *AAssetManager_open(void *mgr, const char *name, int mode) {
	char path[512];
	uint32_t off, len;
	(void)mgr; (void)mode;
	snprintf(path, sizeof(path), "assets/%s", name);
	if (apk_find(path, &off, &len) < 0)
		return NULL;
	asset *a = malloc(sizeof(*a));
	a->offset = off;
	a->length = len;
	return a;
}

int AAsset_openFileDescriptor(asset *a, int32_t *out_start, int32_t *out_length) {
	int fd = apk_fd();
	if (fd < 0)
		return -1;
	*out_start = a->offset;
	*out_length = a->length;
	return fd;
}

void AAsset_close(asset *a) { free(a); }

/* ---- configuration / window --------------------------------------------- */

void *AConfiguration_new(void) { return &fake_config; }
void AConfiguration_delete(void *c) { (void)c; }
void AConfiguration_fromAssetManager(void *c, void *am) { (void)c; (void)am; }
void AConfiguration_getLanguage(void *c, char *out) { (void)c; out[0] = 'e'; out[1] = 'n'; }
void AConfiguration_getCountry(void *c, char *out) { (void)c; out[0] = 'U'; out[1] = 'S'; }
int32_t ANativeWindow_setBuffersGeometry(void *w, int32_t width, int32_t height, int32_t format) { (void)w; (void)width; (void)height; (void)format; return 0; }

/* ---- EGL ---------------------------------------------------------------- */

#define EGL_ALPHA_SIZE 0x3021
#define EGL_BLUE_SIZE 0x3022
#define EGL_GREEN_SIZE 0x3023
#define EGL_RED_SIZE 0x3024
#define EGL_DEPTH_SIZE 0x3025
#define EGL_STENCIL_SIZE 0x3026
#define EGL_NATIVE_VISUAL_ID 0x302E
#define EGL_HEIGHT 0x3056
#define EGL_WIDTH 0x3057

void *egl_GetDisplay(void *native) { (void)native; return (void *)1; }
int egl_Initialize(void *dpy, int *major, int *minor) {
	(void)dpy;
	if (major) *major = 1;
	if (minor) *minor = 4;
	return 1;
}
int egl_ChooseConfig(void *dpy, const int *attribs, void **configs, int size, int *num) {
	(void)dpy; (void)attribs;
	if (configs && size > 0)
		configs[0] = (void *)1;
	if (num)
		*num = 1;
	return 1;
}
int egl_GetConfigAttrib(void *dpy, void *config, int attrib, int *value) {
	(void)dpy; (void)config;
	switch (attrib) {
	case EGL_RED_SIZE:
	case EGL_GREEN_SIZE:
	case EGL_BLUE_SIZE:
	case EGL_ALPHA_SIZE:
	case EGL_STENCIL_SIZE:
		*value = 8;
		break;
	case EGL_DEPTH_SIZE:
		*value = 24;
		break;
	case EGL_NATIVE_VISUAL_ID:
		*value = 1;
		break;
	default:
		*value = 0;
	}
	return 1;
}
void *egl_CreateContext(void *dpy, void *config, void *share, const int *attribs) { (void)dpy; (void)config; (void)share; (void)attribs; return (void *)1; }
void *egl_CreateWindowSurface(void *dpy, void *config, void *win, const int *attribs) { (void)dpy; (void)config; (void)win; (void)attribs; return (void *)1; }
int egl_DestroySurface(void *dpy, void *surface) { (void)dpy; (void)surface; return 1; }
int egl_MakeCurrent(void *dpy, void *draw, void *read, void *ctx) { (void)dpy; (void)draw; (void)read; (void)ctx; return 1; }
int egl_QuerySurface(void *dpy, void *surface, int attrib, int *value) {
	(void)dpy; (void)surface;
	if (attrib == EGL_WIDTH)
		*value = SCREEN_W;
	else if (attrib == EGL_HEIGHT)
		*value = SCREEN_H;
	else
		*value = 0;
	return 1;
}
int egl_SwapInterval(void *dpy, int interval) { (void)dpy; (void)interval; return 1; }
int egl_SwapBuffers(void *dpy, void *surface) {
	(void)dpy; (void)surface;
	if (pointer.visible && !pointer.unplaced)
		pointer_draw(pointer.x, pointer.y, pointer.focus_radius);
	plat_gl_swap();
	game_hooks_end_frame();
	return 1;
}

/* ---- entry -------------------------------------------------------------- */

void android_run(void (*android_main)(void *)) {
	memset(&app, 0, sizeof(app));
	activity.vm = jni_vm_ptr;
	activity.env = jni_env_ptr;
	activity.clazz = (void *)0x42424240;
	activity.internalDataPath = plat_data_path();
	activity.externalDataPath = plat_data_path();
	activity.sdkVersion = 15;
	activity.assetManager = &fake_assets;

	app.activity = &activity;
	app.config = &fake_config;
	app.looper = &fake_looper;
	cmd_source.app = &app;
	input_source.app = &app;

	push_cmd(APP_CMD_START);
	push_cmd(APP_CMD_RESUME);
	push_cmd(APP_CMD_INPUT_CHANGED);
	push_cmd(APP_CMD_INIT_WINDOW);
	push_cmd(APP_CMD_GAINED_FOCUS);

	android_main(&app);
}
