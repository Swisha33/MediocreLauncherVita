/*
 * Test harness: runs the game's ARM library on Linux (normally under
 * qemu-arm) against the same shims the Vita build uses, with input replayed
 * from a script.  Two builds: gs_host has a GL that draws nothing and only
 * records; gs_host_gl renders with Mesa's software GLES2 and saves frames.
 *
 *   gs_host <game.apk> <data dir>
 *
 * Environment:
 *   GS_FRAMES=n          stop after n frames (default 300)
 *   GS_INPUT=file        lines of "<frame> down|up|move <id> <x> <y>" or "<frame> key <mask>"
 *   GS_WAV=file          write mixed audio to a WAV file
 *   GS_SHADER_DUMP=dir   write every shader the game compiles   (gs_host)
 *   GS_GL_VERBOSE=1      log more GL calls                      (gs_host)
 *   GS_SHOTS=dir         where gs_host_gl writes frame captures
 *   GS_SHOT_EVERY=n      capture every n-th frame (default 60)
 */
#include <stdarg.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

#include "../source/shim/shim.h"
#include "../source/shim/libc_shim.h"
#include "host.h"
#include "so_host.h"

static const char *data_path, *apk_path;
static int frame, max_frames = 300;
static FILE *wav;
static uint32_t wav_bytes;

typedef struct {
	int frame;
	char what[8];
	int id;
	float x, y;
} script_line;
static script_line script[1024];
static int script_len, script_pos;
static plat_input state;

void plat_log(const char *fmt, ...) {
	va_list va;
	va_start(va, fmt);
	vfprintf(stderr, fmt, va);
	va_end(va);
}

void plat_fatal(const char *fmt, ...) {
	va_list va;
	va_start(va, fmt);
	fprintf(stderr, "FATAL: ");
	vfprintf(stderr, fmt, va);
	fprintf(stderr, "\n");
	va_end(va);
	exit(2);
}

const char *plat_data_path(void) { return data_path; }
const char *plat_apk_path(void) { return apk_path; }

void plat_return_to_launcher(void) {
	fprintf(stderr, "would return to the launcher\n");
	exit(0);
}

static uint64_t slept_us;

uint64_t plat_time_us(void) {
	/* Deterministic clock: one frame is 1/60 s no matter how slow qemu is. */
	return (uint64_t)frame * 16667 + 1000000 + slept_us;
}

/* Sleeping moves that clock too, or a game waiting on it inside one frame
 * would wait for ever. */
void plat_sleep_us(unsigned us) {
	slept_us += us;
	usleep(us > 2000 ? 2000 : us);
}

void plat_poll_input(plat_input *in) {
	while (script_pos < script_len && script[script_pos].frame <= frame) {
		script_line *l = &script[script_pos++];
		if (!strcmp(l->what, "key")) {
			state.buttons = l->id;
			continue;
		}
		int idx = -1;
		for (int i = 0; i < state.num_touch; i++)
			if (state.touch[i].id == l->id)
				idx = i;
		if (!strcmp(l->what, "up")) {
			if (idx >= 0) {
				memmove(&state.touch[idx], &state.touch[idx + 1], (state.num_touch - idx - 1) * sizeof(plat_touch));
				state.num_touch--;
			}
			continue;
		}
		if (idx < 0 && state.num_touch < PLAT_MAX_FINGERS)
			idx = state.num_touch++;
		if (idx >= 0) {
			state.touch[idx].id = l->id;
			state.touch[idx].x = l->x;
			state.touch[idx].y = l->y;
		}
	}
	*in = state;
}

void plat_gl_init(void) {}

uintptr_t plat_so_symbol(const char *name) { return so_host_symbol(name); }

void plat_so_hook(uintptr_t addr, uintptr_t dst) {
	uint32_t *code = (uint32_t *)addr;
	code[0] = 0xe51ff004; /* ldr pc, [pc, #-4] */
	code[1] = dst;
	__builtin___clear_cache((char *)code, (char *)(code + 2));
}

void plat_gl_swap(void) {
	frame++;
	gl_backend_swap(frame);
	if (getenv("GS_MEMLOG") && frame % 100 == 0) {
		struct mallinfo mi = mallinfo();
		fprintf(stderr, "mem: frame %d, %u KB in use, %u KB mapped\n", frame, (unsigned)mi.uordblks / 1024, (unsigned)mi.hblkhd / 1024);
	}
	if (frame >= max_frames) {
		fprintf(stderr, "reached %d frames, stopping\n", frame);
		if (wav) {
			uint32_t v;
			fseek(wav, 4, SEEK_SET);
			v = 36 + wav_bytes;
			fwrite(&v, 4, 1, wav);
			fseek(wav, 40, SEEK_SET);
			fwrite(&wav_bytes, 4, 1, wav);
			fclose(wav);
		}
		_exit(0);
	}
}

int plat_audio_open(void) {
	const char *path = getenv("GS_WAV");
	if (path && (wav = fopen(path, "wb"))) {
		static const uint8_t hdr[44] = { 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0,
			                             0x44, 0xac, 0, 0, 0x10, 0xb1, 2, 0, 4, 0, 16, 0, 'd', 'a', 't', 'a', 0, 0, 0, 0 };
		fwrite(hdr, 1, sizeof(hdr), wav);
	}
	return 0;
}

void plat_audio_write(const int16_t *stereo, int frames) {
	static int last_frame = -1;
	if (wav) {
		fwrite(stereo, 4, frames, wav);
		wav_bytes += frames * 4;
	}
	/* Pace the mixer against the fake clock: ~0.72 grains per video frame. */
	static double owed;
	owed += (double)frames / AUDIO_RATE;
	while (owed > 0) {
		if (frame != last_frame) {
			owed -= 1.0 / 60;
			last_frame = frame;
		} else {
			usleep(1000);
		}
	}
}

void plat_audio_close(void) {}

static void load_script(const char *path) {
	FILE *f = fopen(path, "r");
	char line[128];
	if (!f)
		return;
	while (fgets(line, sizeof(line), f) && script_len < 1024) {
		script_line *l = &script[script_len];
		if (line[0] == '#')
			continue;
		if (sscanf(line, "%d %7s %d %f %f", &l->frame, l->what, &l->id, &l->x, &l->y) >= 3)
			script_len++;
	}
	fclose(f);
}

#include <signal.h>
#include <ucontext.h>
/* Where in the game a crash happened, as offsets a disassembly can be read at. */
static void crash_handler(int sig, siginfo_t *info, void *ctx) {
	ucontext_t *uc = ctx;
	uintptr_t base = so_host_base();
	fprintf(stderr, "CRASH signal %d at %p: pc=%#lx (lib+%#lx) lr=%#lx (lib+%#lx)\n", sig, info->si_addr,
	        uc->uc_mcontext.arm_pc, uc->uc_mcontext.arm_pc - base, uc->uc_mcontext.arm_lr, uc->uc_mcontext.arm_lr - base);
	uintptr_t *sp = (uintptr_t *)uc->uc_mcontext.arm_sp;
	for (int i = 0; i < 64; i++)
		if (sp[i] - base < 0x400000)
			fprintf(stderr, "  stack: lib+%#lx\n", (unsigned long)(sp[i] - base));
	_exit(139);
}

int main(int argc, char **argv) {
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_sigaction = crash_handler;
	sa.sa_flags = SA_SIGINFO;
	sigaction(SIGSEGV, &sa, NULL);
	sigaction(SIGBUS, &sa, NULL);
	sigaction(SIGILL, &sa, NULL);

	if (argc < 3) {
		fprintf(stderr, "usage: %s <game.apk | folder of APKs> <data dir>\n", argv[0]);
		return 1;
	}
	apk_path = argv[1];
	data_path = argv[2];
	mkdir(data_path, 0777);
	if (getenv("GS_FRAMES"))
		max_frames = atoi(getenv("GS_FRAMES"));
	if (getenv("GS_INPUT"))
		load_script(getenv("GS_INPUT"));

	libc_shim_init();
	gl_backend_init();

	/* A folder of APKs goes through the launcher like on the Vita. */
	static launcher_game games[16];
	static launcher_game chosen;
	struct stat st;
	if (!stat(apk_path, &st) && S_ISDIR(st.st_mode)) {
		int count = launcher_scan(apk_path, games, 16);
		if (!count)
			plat_fatal("no games in %s", apk_path);
		int pick = launcher_choose(games, count);
		if (pick < 0)
			return 0;
		chosen = games[pick];
	} else {
		static launcher_game one[1];
		char dir[300];
		snprintf(dir, sizeof(dir), "%s", apk_path);
		char *slash = strrchr(dir, '/');
		if (slash)
			*slash = 0;
		/* just this file: scan its folder and keep the match */
		int count = launcher_scan(slash ? dir : ".", games, 16);
		for (int i = 0; i < count; i++)
			if (!strcmp(strrchr(games[i].path, '/') + 1, slash ? slash + 1 : apk_path))
				one[0] = games[i];
		if (!one[0].path[0])
			plat_fatal("%s is not an APK with an ARMv7 library", apk_path);
		chosen = one[0];
	}
	apk_path = chosen.path;
	fprintf(stderr, "game: %s (%s)\n", chosen.title, chosen.lib);

	if (apk_open(apk_path) < 0)
		plat_fatal("cannot open %s", apk_path);

	uint32_t so_size;
	void *so = apk_read(chosen.lib, &so_size);
	if (!so)
		plat_fatal("cannot read %s", chosen.lib);
	fprintf(stderr, "library: %u bytes\n", so_size);

	int missing = so_host_load(so, so_size);
	if (missing < 0)
		plat_fatal("failed to load the library");
	if (missing)
		fprintf(stderr, "%d unresolved imports\n", missing);
	free(so);
	fprintf(stderr, "loaded at %p\n", (void *)so_host_base());

	/* a game that takes the gamepad itself needs no pointer and no hooks for it */
	controls_setup(chosen.controls, chosen.controls == CONTROLS_KEYS ? 0 : game_hooks_install(chosen.controls == CONTROLS_GRANNY));
	if (strstr(chosen.lib, "libcommute.so"))
		game_hooks_unlock_commute();
	so_host_init();

	void (*android_main)(void *) = (void *)so_host_symbol("android_main");
	if (!android_main)
		plat_fatal("android_main not found");
	android_run(android_main, plat_so_symbol("GameActivity_onCreate") != 0);
	fprintf(stderr, "android_main returned\n");
	return 0;
}
