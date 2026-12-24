/*
 * plat_vita.c -- display, input, audio and logging on the Vita.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <psp2/audioout.h>
#include <psp2/ctrl.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/touch.h>
#include <vitaGL.h>

#include "../platform.h"
#include "vita.h"

/* ---- logging ------------------------------------------------------------ */

static SceUID log_fd = -1;
static SceUID log_mutex = -1;

void vita_log_open(void) {
	log_mutex = sceKernelCreateMutex("gs_log", 0, 0, NULL);
	log_fd = sceIoOpen(DATA_PATH "/log.txt", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
}

static void log_write(const char *text) {
	sceClibPrintf("%s", text);
	if (log_fd >= 0) {
		sceKernelLockMutex(log_mutex, 1, NULL);
		sceIoWrite(log_fd, text, strlen(text));
		sceKernelUnlockMutex(log_mutex, 1);
	}
}

void plat_log(const char *fmt, ...) {
	char buf[1024];
	va_list va;
	va_start(va, fmt);
	vsnprintf(buf, sizeof(buf), fmt, va);
	va_end(va);
	log_write(buf);
}

void plat_fatal(const char *fmt, ...) {
	char buf[512];
	va_list va;
	va_start(va, fmt);
	vsnprintf(buf, sizeof(buf), fmt, va);
	va_end(va);
	log_write("FATAL: ");
	log_write(buf);
	log_write("\n");
	vita_fatal_dialog(buf);
}

/* ---- time --------------------------------------------------------------- */

uint64_t plat_time_us(void) { return sceKernelGetProcessTimeWide(); }
void plat_sleep_us(unsigned us) { sceKernelDelayThread(us ? us : 1); }

/* ---- display ------------------------------------------------------------ */

static int gl_ready;

void plat_gl_init(void) {
	if (gl_ready)
		return;
	vglInitExtended(0, SCREEN_W, SCREEN_H, 12 * 1024 * 1024, SCE_GXM_MULTISAMPLE_NONE);
	gl_ready = 1;
}

void plat_gl_swap(void) { vglSwapBuffers(GL_FALSE); }

/* ---- input --------------------------------------------------------------
 * Menus use the touchscreen, as on a phone.  In a level the buttons press
 * the game's two on-screen controls (and the two item buttons above them):
 *   Cross / R       right action button (jump)
 *   Square / L      left action button (cane)
 *   Triangle        right item button
 *   Circle          left item button
 *   Start           pause / back
 *   Select          menu
 */
static int touch_slot_id[PLAT_MAX_FINGERS]; /* Vita touch id + 1 per slot, 0 = free */

void vita_input_init(void) {
	sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
	sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
}

void plat_poll_input(plat_input *in) {
	SceCtrlData pad;
	SceTouchData touch;

	memset(&pad, 0, sizeof(pad));
	sceCtrlPeekBufferPositive(0, &pad, 1);
	if (pad.buttons & (SCE_CTRL_CROSS | SCE_CTRL_RTRIGGER)) in->buttons |= PLAT_BTN_JUMP;
	if (pad.buttons & (SCE_CTRL_SQUARE | SCE_CTRL_LTRIGGER)) in->buttons |= PLAT_BTN_CANE;
	if (pad.buttons & SCE_CTRL_TRIANGLE) in->buttons |= PLAT_BTN_ITEM_RIGHT;
	if (pad.buttons & SCE_CTRL_CIRCLE) in->buttons |= PLAT_BTN_ITEM_LEFT;
	if (pad.buttons & SCE_CTRL_START) in->buttons |= PLAT_BTN_BACK;
	if (pad.buttons & SCE_CTRL_SELECT) in->buttons |= PLAT_BTN_MENU;

	memset(&touch, 0, sizeof(touch));
	sceTouchPeek(SCE_TOUCH_PORT_FRONT, &touch, 1);

	/* The Vita's touch ids keep counting up; the game expects small ones,
	 * so each finger keeps a slot for as long as it stays down. */
	int seen[PLAT_MAX_FINGERS] = { 0 };
	for (unsigned i = 0; i < touch.reportNum; i++) {
		int id = touch.report[i].id + 1, slot = -1;
		for (int s = 0; s < PLAT_MAX_FINGERS; s++)
			if (touch_slot_id[s] == id)
				slot = s;
		for (int s = 0; slot < 0 && s < PLAT_MAX_FINGERS; s++)
			if (!touch_slot_id[s])
				slot = s;
		if (slot < 0)
			continue;
		touch_slot_id[slot] = id;
		seen[slot] = 1;

		plat_touch *t = &in->touch[in->num_touch++];
		t->id = slot;
		/* The front panel reports 1920x1088. */
		t->x = touch.report[i].x * (SCREEN_W / 1920.0f);
		t->y = touch.report[i].y * (SCREEN_H / 1088.0f);
	}
	for (int s = 0; s < PLAT_MAX_FINGERS; s++)
		if (!seen[s])
			touch_slot_id[s] = 0;
}

/* ---- audio -------------------------------------------------------------- */

static int audio_port = -1;

int plat_audio_open(void) {
	audio_port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, AUDIO_GRAIN, AUDIO_RATE, SCE_AUDIO_OUT_MODE_STEREO);
	if (audio_port < 0)
		return -1;
	int vol[2] = { SCE_AUDIO_VOLUME_0DB, SCE_AUDIO_VOLUME_0DB };
	sceAudioOutSetVolume(audio_port, SCE_AUDIO_VOLUME_FLAG_L_CH | SCE_AUDIO_VOLUME_FLAG_R_CH, vol);
	return 0;
}

void plat_audio_write(const int16_t *stereo, int frames) {
	(void)frames;
	sceAudioOutOutput(audio_port, stereo);
}

void plat_audio_close(void) {
	if (audio_port >= 0)
		sceAudioOutReleasePort(audio_port);
	audio_port = -1;
}
