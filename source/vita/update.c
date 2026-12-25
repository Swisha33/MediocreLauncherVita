/*
 * Updating the launcher from its GitHub releases.
 *
 * Every release carries two files: version.txt, a build number, and the
 * VPK.  If the number there is higher than the one this build was made
 * with, the user is asked; on yes the VPK is downloaded and unpacked over
 * the installed app, and the launcher starts again.  A VPK is a zip, so the
 * reader for the games' APKs does the unpacking.
 *
 * Without a connection, or if anything fails, the launcher just carries on.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <curl/curl.h>
#include <psp2/appmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/sysmodule.h>

#include "../platform.h"
#include "../shim/shim.h"
#include "vita.h"

#ifndef BUILD_NUMBER
#define BUILD_NUMBER 0
#endif
#ifndef UPDATE_URL
#define UPDATE_URL ""
#endif

#define APP_DIR "ux0:app/MEDL00001/"
#define DOWNLOAD DATA_ROOT "/update.vpk"
#define NET_POOL (1024 * 1024)

static const float BG[3] = { 0.11f, 0.13f, 0.17f };

static void screen(const char *title, const char *line1, const char *line2, const char *keys) {
	overlay_begin(BG[0], BG[1], BG[2]);
	overlay_text(48, 40, 4, title, 0.91f, 0.93f, 0.94f);
	if (line1)
		overlay_text(48, 140, 3, line1, 0.91f, 0.93f, 0.94f);
	if (line2)
		overlay_text(48, 190, 2, line2, 0.6f, 0.6f, 0.6f);
	if (keys)
		overlay_text(48, SCREEN_H - 36, 2, keys, 0.6f, 0.6f, 0.6f);
	plat_gl_swap();
}

static int online(void) {
	static void *pool;
	int state = 0;

	sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
	if (!pool) {
		SceNetInitParam param;
		pool = malloc(NET_POOL);
		param.memory = pool;
		param.size = NET_POOL;
		param.flags = 0;
		sceNetInit(&param); /* fails harmlessly if the C library was first */
		sceNetCtlInit();
	}
	if (sceNetCtlInetGetState(&state) < 0 || state != SCE_NETCTL_STATE_CONNECTED)
		return 0;
	curl_global_init(CURL_GLOBAL_DEFAULT);
	return 1;
}

typedef struct {
	char *text;   /* collect here, up to cap ... */
	size_t len, cap;
	SceUID file;  /* ... or write to this file */
	int failed;
} sink;

static size_t on_data(char *data, size_t size, size_t n, void *arg) {
	sink *s = arg;
	size_t len = size * n;
	if (s->text) {
		if (s->len + len >= s->cap)
			len = s->cap - 1 - s->len;
		memcpy(s->text + s->len, data, len);
		s->len += len;
		s->text[s->len] = 0;
		return size * n;
	}
	if (sceIoWrite(s->file, data, len) != (int)len) {
		s->failed = 1;
		return 0;
	}
	s->len += len;
	return len;
}

static int on_progress(void *arg, curl_off_t total, curl_off_t now, curl_off_t ut, curl_off_t un) {
	static int last = -1;
	int percent = total > 0 ? (int)(now * 100 / total) : 0;
	(void)arg, (void)ut, (void)un;
	if (percent != last) {
		char line[48];
		last = percent;
		snprintf(line, sizeof(line), "Downloading... %d%%", percent);
		screen("Updating", line, NULL, NULL);
	}
	return 0;
}

static int fetch(const char *name, sink *s, int timeout, int progress) {
	char url[256];
	long status = 0;
	CURL *c = curl_easy_init();
	if (!c)
		return -1;
	snprintf(url, sizeof(url), "%s%s", UPDATE_URL, name);
	curl_easy_setopt(c, CURLOPT_URL, url);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_MAXREDIRS, 8L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, (long)timeout);
	curl_easy_setopt(c, CURLOPT_USERAGENT, "mediocre-launcher");
	/* There is no certificate store on the Vita to check against. */
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
	curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_data);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, s);
	if (progress) {
		curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
		curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
	}
	CURLcode r = curl_easy_perform(c);
	curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
	curl_easy_cleanup(c);
	if (r != CURLE_OK || status != 200 || s->failed) {
		plat_log("update: %s: %s, status %ld\n", name, curl_easy_strerror(r), status);
		return -1;
	}
	return 0;
}

static int write_file(const char *path, const void *data, uint32_t len) {
	SceUID fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
	if (fd < 0) {
		plat_log("update: opening %s: 0x%08x\n", path, (unsigned)fd);
		return -1;
	}
	/* in pieces: one write of a whole eboot.bin is refused */
	for (uint32_t done = 0; done < len;) {
		uint32_t n = len - done > 65536 ? 65536 : len - done;
		int r = sceIoWrite(fd, (const char *)data + done, n);
		if (r <= 0) {
			plat_log("update: writing %s at %u: 0x%08x\n", path, (unsigned)done, (unsigned)r);
			sceIoClose(fd);
			return -1;
		}
		done += r;
	}
	sceIoClose(fd);
	return 0;
}

/* Unpack the downloaded package over the installed app. */
static int unpack(void) {
	uint32_t len;
	const char *name;
	char path[300];

	if (apk_open(DOWNLOAD) < 0)
		return -1;
	/* A package without these is not ours; leave the app alone. */
	int ours = 0;
	for (int i = 0; (name = apk_entry_name(i, &len)) != NULL; i++)
		if (!strcmp(name, "eboot.bin") || !strcmp(name, "sce_sys/param.sfo"))
			ours++;
	if (ours != 2) {
		plat_log("update: the download is not a launcher package\n");
		return -1;
	}

	/* While the app's folder is mounted as app0: nothing can be written
	 * into it (0x8001000d).  Nothing here reads from app0: any more. */
	int r0 = sceAppMgrUmount("app0:");
	if (r0 < 0)
		plat_log("update: unmounting app0: 0x%08x\n", (unsigned)r0);

	/* Everything else first, the program itself last: if something goes
	 * wrong on the way, what is installed still starts. */
	for (int pass = 0; pass < 2; pass++)
		for (int i = 0; (name = apk_entry_name(i, &len)) != NULL; i++) {
			size_t n = strlen(name);
			if (!n || name[n - 1] == '/' || strstr(name, "..") || n > 200)
				continue;
			if ((strcmp(name, "eboot.bin") == 0) != pass)
				continue;
			/* the folders on the way */
			snprintf(path, sizeof(path), APP_DIR "%s", name);
			for (char *p = path + strlen(APP_DIR); *p; p++)
				if (*p == '/') {
					*p = 0;
					sceIoMkdir(path, 0777);
					*p = '/';
				}
			void *data = apk_read(name, &len);
			if (!data)
				return -1;
			int r = write_file(path, data, len);
			free(data);
			if (r < 0)
				return -1;
		}
	return 0;
}

static int ask(int build) {
	char line[64];
	uint32_t last = ~0u;
	snprintf(line, sizeof(line), "Build %d is available (this is build %d).", build, BUILD_NUMBER);
	for (;;) {
		plat_input in;
		memset(&in, 0, sizeof(in));
		plat_poll_input(&in);
		uint32_t pressed = in.buttons & ~last;
		last = in.buttons;
		if (pressed & PLAT_BTN_CONFIRM)
			return 1;
		if (in.quit || (pressed & (PLAT_BTN_CANCEL | PLAT_BTN_BACK)))
			return 0;
		screen("Update the launcher?", line, "Games and saves are not touched.", "Cross: update    Circle: not now");
	}
}

static void wait_and_show(const char *title, const char *line) {
	for (int i = 0; i < 240; i++)
		screen(title, line, "Details are in " DATA_ROOT "/log.txt", NULL);
}

void vita_update(void) {
	char text[32] = "";
	sink version = { .text = text, .cap = sizeof(text) };

	plat_log("launcher build %d\n", BUILD_NUMBER);
	if (!UPDATE_URL[0] || !online())
		return;
	if (fetch("version.txt", &version, 8, 0) < 0)
		return;
	int build = atoi(text);
	plat_log("update: newest build is %d\n", build);
	if (build <= BUILD_NUMBER) {
		plat_log("update: up to date\n");
		return;
	}

	plat_gl_init();
	if (!ask(build))
		return;

	screen("Updating", "Downloading...", NULL, NULL);
	sink file = { .file = sceIoOpen(DOWNLOAD, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777) };
	if (file.file < 0)
		return;
	int r = fetch("MediocreLauncher.vpk", &file, 300, 1);
	sceIoClose(file.file);
	if (r < 0) {
		sceIoRemove(DOWNLOAD);
		wait_and_show("Update failed", "The download did not complete.");
		return;
	}

	screen("Updating", "Installing...", NULL, NULL);
	r = unpack();
	sceIoRemove(DOWNLOAD);
	if (r < 0) {
		wait_and_show("Update failed", "The new version could not be installed.");
		return;
	}
	plat_log("update: installed build %d, restarting\n", build);
	plat_return_to_launcher();
}
