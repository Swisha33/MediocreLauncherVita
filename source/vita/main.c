/*
 * Granny Smith loader for the PS Vita.
 *
 * Loads the ARM library out of the user's own copy of the Android game and
 * runs it against a thin imitation of the Android NDK (see source/shim).
 * No game code or data is part of this program.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <kubridge.h>
#include <psp2/apputil.h>
#include <psp2/common_dialog.h>
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/clib.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/message_dialog.h>
#include <psp2/power.h>
#include <psp2/vshbridge.h>
#include <vitaGL.h>

#include "../shim/libc_shim.h"
#include "../shim/shim.h"
#include "so_util.h"
#include "vita.h"

#define LOAD_ADDRESS 0x98000000
#define GAME_STACK (4 * 1024 * 1024)

/* Leave the rest of the address space to vitaGL for textures. */
int _newlib_heap_size_user = 128 * 1024 * 1024;

static so_module game;
static char apk_path[300];

const char *plat_data_path(void) { return DATA_PATH; }
const char *plat_apk_path(void) { return apk_path; }

void plat_module_exidx(uintptr_t *base, int *count) {
	*base = game.exidx_base;
	*count = game.exidx_size / 8;
}

uintptr_t plat_so_symbol(const char *name) { return so_symbol(&game, name); }
void plat_so_hook(uintptr_t addr, uintptr_t dst) { hook_arm(addr, dst); }

void vita_fatal_dialog(const char *text) {
	SceMsgDialogParam param;
	SceMsgDialogUserMessageParam msg;

	vglInit(0);

	sceMsgDialogParamInit(&param);
	memset(&msg, 0, sizeof(msg));
	msg.buttonType = SCE_MSG_DIALOG_BUTTON_TYPE_OK;
	msg.msg = (const SceChar8 *)text;
	param.mode = SCE_MSG_DIALOG_MODE_USER_MSG;
	param.userMsgParam = &msg;
	sceMsgDialogInit(&param);

	while (sceMsgDialogGetStatus() != SCE_COMMON_DIALOG_STATUS_FINISHED)
		vglSwapBuffers(GL_TRUE);
	sceMsgDialogTerm();

	sceKernelExitProcess(0);
	for (;;)
		;
}

static int file_exists(const char *path) {
	SceIoStat st;
	return sceIoGetstat(path, &st) >= 0;
}

/* Accept the APK under any name, so it can be copied over as downloaded. */
static int find_apk(void) {
	snprintf(apk_path, sizeof(apk_path), DATA_PATH "/game.apk");
	if (file_exists(apk_path))
		return 0;

	SceUID dir = sceIoDopen(DATA_PATH);
	if (dir < 0)
		return -1;
	SceIoDirent ent;
	int found = -1;
	memset(&ent, 0, sizeof(ent));
	while (found < 0 && sceIoDread(dir, &ent) > 0) {
		size_t n = strlen(ent.d_name);
		if (n > 4 && !strcasecmp(ent.d_name + n - 4, ".apk")) {
			snprintf(apk_path, sizeof(apk_path), DATA_PATH "/%s", ent.d_name);
			found = 0;
		}
	}
	sceIoDclose(dir);
	return found;
}

static void *game_thread(void *arg) {
	void (*android_main)(void *) = arg;
	plat_gl_init();
	android_run(android_main);
	return NULL;
}

int main(void) {
	SceAppUtilInitParam init_param;
	SceAppUtilBootParam boot_param;
	memset(&init_param, 0, sizeof(init_param));
	memset(&boot_param, 0, sizeof(boot_param));
	sceAppUtilInit(&init_param, &boot_param);

	scePowerSetArmClockFrequency(444);
	scePowerSetBusClockFrequency(222);
	scePowerSetGpuClockFrequency(222);
	scePowerSetGpuXbarClockFrequency(166);

	sceIoMkdir("ux0:data", 0777);
	sceIoMkdir(DATA_PATH, 0777);
	vita_log_open();
	vita_input_init();
	libc_shim_init();

	int search[2];
	if (_vshKernelSearchModuleByName("kubridge", search) < 0)
		plat_fatal("kubridge.skprx is not installed.\n\nInstall it (for example with VitaDeploy or from the kubridge releases), reboot and try again.");

	if (!file_exists("ur0:/data/libshacccg.suprx") && !file_exists("ur0:/data/external/libshacccg.suprx"))
		plat_fatal("libshacccg.suprx is missing.\n\nIt is needed to compile the game's shaders. Install it to ur0:data/ and try again.");

	if (find_apk() < 0 || apk_open(apk_path) < 0)
		plat_fatal("Game data not found.\n\nCopy your Granny Smith .apk into\n" DATA_PATH "/\nand start again.");
	plat_log("apk: %s\n", apk_path);

	uint32_t so_size = 0;
	void *so_image = apk_read(SO_NAME, &so_size);
	if (!so_image)
		plat_fatal("This APK has no " SO_NAME ".\n\nAn ARMv7 build of the game is required.");

	if (so_mem_load(&game, so_image, so_size, LOAD_ADDRESS) < 0)
		plat_fatal("Could not load the game library (so_mem_load failed).");
	free(so_image);

	/* One table for so_util: our shims first, then GL. */
	int total = shim_symbols_count + gl_symbols_count;
	so_default_dynlib *table = malloc(total * sizeof(*table));
	for (int i = 0; i < shim_symbols_count; i++) {
		table[i].symbol = shim_symbols[i].symbol;
		table[i].func = shim_symbols[i].func;
	}
	for (int i = 0; i < gl_symbols_count; i++) {
		table[shim_symbols_count + i].symbol = gl_symbols[i].symbol;
		table[shim_symbols_count + i].func = gl_symbols[i].func;
	}

	so_relocate(&game);
	so_resolve(&game, table, total * sizeof(*table), 0);
	controls_know_state(game_hooks_install());
	so_flush_caches(&game);
	so_initialize(&game);
	plat_log("library loaded at 0x%08x\n", (unsigned)game.text_base);

	void *android_main = (void *)so_symbol(&game, "android_main");
	if (!android_main)
		plat_fatal("android_main not found in the game library.");

	pthread_t thread;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, GAME_STACK);
	pthread_create(&thread, &attr, game_thread, android_main);
	pthread_join(thread, NULL);

	plat_log("game exited\n");
	sceKernelExitProcess(0);
	return 0;
}
