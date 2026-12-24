/*
 * Launcher for Mediocre's Android games on the PS Vita.
 *
 * Finds the user's own APKs in the data folder, loads the ARM library out
 * of the chosen one and runs it against a thin imitation of the Android NDK
 * (see source/shim).  No game code or data is part of this program.
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <kubridge.h>
#include <psp2/appmgr.h>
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
/* Does Not Commute alone holds some 140 MB */
int _newlib_heap_size_user = 256 * 1024 * 1024;

static so_module game;
static launcher_game chosen;
static char data_path[400];

const char *plat_data_path(void) { return data_path; }
const char *plat_apk_path(void) { return chosen.path; }

void plat_module_exidx(uintptr_t *base, int *count) {
	*base = game.exidx_base;
	*count = game.exidx_size / 8;
}

uintptr_t plat_so_symbol(const char *name) { return so_symbol(&game, name); }
void plat_so_hook(uintptr_t addr, uintptr_t dst) { hook_arm(addr, dst); }

void vita_fatal_dialog(const char *text) {
	SceMsgDialogParam param;
	SceMsgDialogUserMessageParam msg;

	plat_gl_init();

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

void plat_return_to_launcher(void) {
	/* Starting over is the one way to get rid of a loaded game. */
	sceAppMgrLoadExec("app0:/eboot.bin", NULL, NULL);
	sceKernelExitProcess(0);
	for (;;) {}
}

/*
 * A crash in a game would otherwise leave nothing but a core dump.  This
 * writes where it happened to the log: addresses inside the game's library
 * as offsets into it, the rest as they are (the launcher's own code and
 * vitaGL, to be looked up in the launcher's ELF).
 */
static void describe(const char *what, uint32_t addr) {
	if (game.text_base && addr >= game.text_base && addr < game.text_base + game.text_size)
		plat_log("  %s: game library + 0x%x\n", what, (unsigned)(addr - game.text_base));
	else
		plat_log("  %s: 0x%08x\n", what, (unsigned)addr);
}

static void abort_handler(KuKernelAbortContext *ctx) {
	static int once;
	if (once++)
		sceKernelExitProcess(0);
	plat_log("CRASH (%s) accessing 0x%08x\n", ctx->abortType == KU_KERNEL_ABORT_TYPE_DATA_ABORT ? "data" : "code", (unsigned)ctx->FAR);
	describe("pc", ctx->pc);
	describe("lr", ctx->lr);
	plat_log("  r0=%08x r1=%08x r2=%08x r3=%08x r4=%08x r5=%08x r6=%08x r7=%08x\n", (unsigned)ctx->r0, (unsigned)ctx->r1,
	         (unsigned)ctx->r2, (unsigned)ctx->r3, (unsigned)ctx->r4, (unsigned)ctx->r5, (unsigned)ctx->r6, (unsigned)ctx->r7);
	plat_log("  r8=%08x r9=%08x r10=%08x r11=%08x r12=%08x sp=%08x\n", (unsigned)ctx->r8, (unsigned)ctx->r9, (unsigned)ctx->r10,
	         (unsigned)ctx->r11, (unsigned)ctx->r12, (unsigned)ctx->sp);
	/* what on the stack looks like a return address */
	const uint32_t *sp = (const uint32_t *)(ctx->sp & ~3u);
	int shown = 0;
	for (int i = 0; i < 400 && shown < 24; i++) {
		uint32_t v = sp[i];
		int in_game = game.text_base && v >= game.text_base && v < game.text_base + game.text_size;
		if (in_game || (v >= 0x81000000 && v < 0x81400000)) {
			describe("stack", v);
			shown++;
		}
	}
	/* no dialog: drawing one from here, possibly in the middle of a GL call,
	 * is asking for a second crash */
	sceKernelExitProcess(0);
}

#define MAX_GAMES 16

/* Imports nothing here provides would crash when called, somewhere in the
 * middle of the game; better to say so up front and name them. */
static int count_missing(const so_default_dynlib *table, int total) {
	int missing = 0;
	for (unsigned i = 0; i < game.num_dynsym; i++) {
		const Elf32_Sym *sym = &game.dynsym[i];
		const char *name = game.dynstr + sym->st_name;
		int found = 0;
		if (sym->st_shndx != SHN_UNDEF || !*name || ELF32_ST_BIND(sym->st_info) == STB_WEAK)
			continue;
		for (int j = 0; j < total && !found; j++)
			found = !strcmp(name, table[j].symbol);
		if (!found) {
			plat_log("missing import: %s\n", name);
			missing++;
		}
	}
	return missing;
}

static void *game_thread(void *arg) {
	static launcher_game games[MAX_GAMES];
	(void)arg;

	vita_update();

	int count = launcher_scan(DATA_ROOT, games, MAX_GAMES);
	if (!count)
		plat_fatal("No games found.\n\nCopy the .apk of a Mediocre game you own into\n" DATA_ROOT "/\nand start again.");
	int pick = launcher_choose(games, count);
	if (pick < 0)
		return NULL;
	chosen = games[pick];
	plat_log("starting %s from %s\n", chosen.title, chosen.path);

	snprintf(data_path, sizeof(data_path), DATA_ROOT "/%s", chosen.save_dir);
	sceIoMkdir(data_path, 0777);

	uint32_t so_size = 0;
	void *so_image = apk_open(chosen.path) < 0 ? NULL : apk_read(chosen.lib, &so_size);
	if (!so_image)
		plat_fatal("Could not read %s from the APK.", chosen.lib);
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

	void *android_main = (void *)so_symbol(&game, "android_main");
	if (!android_main)
		plat_fatal("%s is not supported yet.\n\nIts library has no android_main, so it starts up in a way this launcher does not handle.", chosen.title);
	int missing = count_missing(table, total);
	if (missing)
		plat_fatal("%s is not supported yet.\n\nIt needs %d system functions this launcher does not provide. They are listed in\n" DATA_ROOT "/log.txt", chosen.title, missing);

	so_relocate(&game);
	so_resolve(&game, table, total * sizeof(*table), 0);
	/* a game that takes the gamepad itself needs no pointer and no hooks for it */
	controls_setup(chosen.controls, chosen.controls == CONTROLS_KEYS ? 0 : game_hooks_install(chosen.controls == CONTROLS_GRANNY));
	if (strstr(chosen.lib, "libcommute.so"))
		game_hooks_unlock_commute();
	so_flush_caches(&game);
	so_initialize(&game);
	plat_log("library loaded at 0x%08x\n", (unsigned)game.text_base);

	plat_gl_init();
	android_run(android_main, so_symbol(&game, "GameActivity_onCreate") != 0);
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
	sceIoMkdir(DATA_ROOT, 0777);
	vita_log_open();
	vita_input_init();
	libc_shim_init();

	int search[2];
	if (_vshKernelSearchModuleByName("kubridge", search) < 0)
		plat_fatal("kubridge.skprx is not installed.\n\nInstall it (for example with VitaDeploy or from the kubridge releases), reboot and try again.");
	kuKernelRegisterAbortHandler(abort_handler, NULL, NULL);

	if (!file_exists("ur0:/data/libshacccg.suprx") && !file_exists("ur0:/data/external/libshacccg.suprx"))
		plat_fatal("libshacccg.suprx is missing.\n\nIt is needed to compile the games' shaders. Install it to ur0:data/ and try again.");

	/* The games want more stack than the main thread has. */
	pthread_t thread;
	pthread_attr_t attr;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, GAME_STACK);
	pthread_create(&thread, &attr, game_thread, NULL);
	pthread_join(thread, NULL);

	plat_log("exiting\n");
	sceKernelExitProcess(0);
	return 0;
}
