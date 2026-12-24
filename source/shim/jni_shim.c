/*
 * jni_shim.c -- the game's only use of Java is one method on its activity,
 * String command(String), used for a handful of device queries.  This is a
 * JNIEnv with just enough behind it to answer those.
 */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shim.h"

#define JSTR_MAGIC 0x4a535452

typedef struct {
	uint32_t magic;
	char text[];
} jstr;

static void *make_jstr(const char *s) {
	jstr *j = malloc(sizeof(*j) + strlen(s) + 1);
	j->magic = JSTR_MAGIC;
	strcpy(j->text, s);
	return j;
}

/*
 * The games can only ask for a web page to be opened, which means nothing
 * here.  Their "more games" buttons ask for the studio's store page, and
 * that one has an obvious meaning: back to the list of games.
 */
static void open_url(const char *url) {
	if (strstr(url, "developer?id=Mediocre") || strstr(url, "mediocreab") || strstr(url, "moregames") || strstr(url, "pub:Mediocre")) {
		plat_log("more games: back to the launcher\n");
		plat_return_to_launcher();
	}
	plat_log("not opening %s\n", url);
}

static const char *run_command(const char *cmd) {
	if (!strncmp(cmd, "visiturl ", 9)) {
		open_url(cmd + 9);
		return "";
	}
	if (!strcmp(cmd, "quit")) {
		android_request_quit();
		return "";
	}
	if (!strcmp(cmd, "getdensity"))
		return "220"; /* the Vita's panel is 220 dpi */
	if (!strcmp(cmd, "getmodelname"))
		return "PS Vita";
	if (!strcmp(cmd, "getosname"))
		return "Android";
	/* Does Not Commute has Java time its frames, and stands still without */
	if (!strcmp(cmd, "getDeltaTime")) {
		static char text[32];
		static uint64_t last;
		uint64_t now = plat_time_us();
		double dt = last ? (now - last) / 1e6 : 1 / 60.0;
		last = now;
		snprintf(text, sizeof(text), "%f", dt < 0.001 ? 0.001 : dt > 0.1 ? 0.1 : dt);
		return text;
	}
	/* There is no shop here to ask, so what can be bought counts as owned;
	 * the user's APK is what decides which game this is. */
	if (!strncmp(cmd, "storeisrestored", 15))
		return "true";
	if (getenv("GS_JNI_LOG"))
		plat_log("java command: %s\n", cmd);
	/* setalwayson, visiturl: nothing to do here */
	return "";
}

static void *NewStringUTF(void *env, const char *s) { (void)env; return make_jstr(s ? s : ""); }

static const char *GetStringUTFChars(void *env, void *s, uint8_t *is_copy) {
	jstr *j = s;
	(void)env;
	if (is_copy)
		*is_copy = 0;
	return (j && j->magic == JSTR_MAGIC) ? j->text : "";
}

static void ReleaseStringUTFChars(void *env, void *s, const char *chars) { (void)env; (void)s; (void)chars; }

static void DeleteLocalRef(void *env, void *ref) {
	jstr *j = ref;
	(void)env;
	/* Only strings are heap objects; classes and the activity are tokens. */
	if (((uintptr_t)ref & 3) == 0 && (uintptr_t)ref > 0x10000 && ref != (void *)0x42424240 && ref != (void *)0x43434340 && j->magic == JSTR_MAGIC) {
		j->magic = 0;
		free(j);
	}
}

/* A method ID is the method's name. */
static void *GetMethodID(void *env, void *cls, const char *name, const char *sig) {
	static char names[32][32];
	static int count;
	(void)env; (void)cls; (void)sig;
	for (int i = 0; i < count; i++)
		if (!strcmp(names[i], name))
			return names[i];
	if (count == 32)
		return names[0];
	snprintf(names[count], sizeof(names[0]), "%s", name);
	return names[count++];
}

static const char *text_arg(va_list va) {
	jstr *arg = va_arg(va, jstr *);
	return (arg && ((uintptr_t)arg & 3) == 0 && (uintptr_t)arg > 0x10000 && arg->magic == JSTR_MAGIC) ? arg->text : "";
}

static void *CallObjectMethodV(void *env, void *obj, const char *method, va_list va) {
	(void)env; (void)obj;
	if (!strcmp(method, "command"))
		return make_jstr(run_command(text_arg(va)));
	if (!strcmp(method, "getModel"))
		return make_jstr("PS Vita");
	if (!strcmp(method, "getOsVersion"))
		return make_jstr("4.0");
	return make_jstr("");
}

static void *CallObjectMethod(void *env, void *obj, const char *method, ...) {
	va_list va;
	va_start(va, method);
	void *r = CallObjectMethodV(env, obj, method, va);
	va_end(va);
	return r;
}

/* The first Sprinkle asks through methods of their own instead of command() */
static int sprinkle_mask;

static int CallIntMethodV(void *env, void *obj, const char *method, va_list va) {
	(void)env; (void)obj; (void)va;
	if (!strcmp(method, "getDensity"))
		return 220;
	if (!strcmp(method, "getMask"))
		return sprinkle_mask;
	if (!strcmp(method, "hasLicense"))
		return 1;
	return 0;
}

static int CallIntMethod(void *env, void *obj, const char *method, ...) {
	va_list va;
	va_start(va, method);
	int r = CallIntMethodV(env, obj, method, va);
	va_end(va);
	return r;
}

static void CallVoidMethodV(void *env, void *obj, const char *method, va_list va) {
	(void)env; (void)obj;
	if (!strcmp(method, "setMask"))
		sprinkle_mask = va_arg(va, int);
	else if (!strcmp(method, "launchURL"))
		open_url(text_arg(va));
	else if (!strcmp(method, "backRequestQuit"))
		android_request_quit();
}

static void CallVoidMethod(void *env, void *obj, const char *method, ...) {
	va_list va;
	va_start(va, method);
	CallVoidMethodV(env, obj, method, va);
	va_end(va);
}

static void *NewGlobalRef(void *env, void *obj) { (void)env; return obj; }
static void *GetObjectClass(void *env, void *obj) { (void)env; (void)obj; return (void *)0x43434340; }
static uint8_t ExceptionCheck(void *env) { (void)env; return 0; }

/* Anything else the game might reach for is logged, not crashed on. */
#define STUB(n) static intptr_t jni_stub_##n(void) { plat_log("JNI: unimplemented call #%d\n", n); return 0; }
#define STUB8(n) STUB(n##0) STUB(n##1) STUB(n##2) STUB(n##3) STUB(n##4) STUB(n##5) STUB(n##6) STUB(n##7)
#define STUB64(n) STUB8(n##0) STUB8(n##1) STUB8(n##2) STUB8(n##3) STUB8(n##4) STUB8(n##5) STUB8(n##6) STUB8(n##7)
STUB64(10) STUB64(11) STUB64(12) STUB64(13)
#define REF(n) (void *)jni_stub_##n,
#define REF8(n) REF(n##0) REF(n##1) REF(n##2) REF(n##3) REF(n##4) REF(n##5) REF(n##6) REF(n##7)
#define REF64(n) REF8(n##0) REF8(n##1) REF8(n##2) REF8(n##3) REF8(n##4) REF8(n##5) REF8(n##6) REF8(n##7)

static void *env_table[256] = { REF64(10) REF64(11) REF64(12) REF64(13) };
static void *env_obj = env_table;

static int AttachCurrentThread(void *vm, void **env, void *args) {
	(void)vm; (void)args;
	*env = &env_obj;
	return 0;
}
static int DetachCurrentThread(void *vm) { (void)vm; return 0; }
static int GetEnv(void *vm, void **env, int version) {
	(void)vm; (void)version;
	*env = &env_obj;
	return 0;
}

static void *vm_table[8] = { 0, 0, 0, (void *)DetachCurrentThread, (void *)AttachCurrentThread, (void *)DetachCurrentThread, (void *)GetEnv, (void *)AttachCurrentThread };
static void *vm_obj = vm_table;

void *jni_vm_ptr = &vm_obj;
void *jni_env_ptr = &env_obj;

__attribute__((constructor)) static void jni_shim_init(void) {
	env_table[21] = (void *)NewGlobalRef;
	env_table[23] = (void *)DeleteLocalRef;
	env_table[22] = (void *)DeleteLocalRef; /* DeleteGlobalRef */
	env_table[31] = (void *)GetObjectClass;
	env_table[33] = (void *)GetMethodID;
	env_table[34] = (void *)CallObjectMethod;
	env_table[35] = (void *)CallObjectMethodV;
	env_table[37] = (void *)CallIntMethod; /* boolean */
	env_table[38] = (void *)CallIntMethodV;
	env_table[49] = (void *)CallIntMethod;
	env_table[50] = (void *)CallIntMethodV;
	env_table[61] = (void *)CallVoidMethod;
	env_table[62] = (void *)CallVoidMethodV;
	env_table[167] = (void *)NewStringUTF;
	env_table[169] = (void *)GetStringUTFChars;
	env_table[170] = (void *)ReleaseStringUTFChars;
	env_table[228] = (void *)ExceptionCheck;
}
