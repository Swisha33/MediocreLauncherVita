/*
 * libc_extra.c -- what the newer games import on top of libc_shim.c.
 *
 * They are built with a recent NDK: fortified variants of the usual calls
 * (__memcpy_chk and friends), the locale and wide character functions that
 * the C++ library is written against, and a few more pthread calls.
 */
#include <errno.h>
#include <malloc.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#include "shim.h"

/* ---- fortified calls: the extra arguments are buffer sizes --------------- */

void *memcpy_chk_shim(void *dst, const void *src, size_t n, size_t dst_len) { (void)dst_len; return memcpy(dst, src, n); }
char *strncpy_chk2_shim(char *dst, const char *src, size_t n, size_t dst_len, size_t src_len) { (void)dst_len; (void)src_len; return strncpy(dst, src, n); }
char *strchr_chk_shim(const char *s, int c, size_t len) { (void)len; return strchr(s, c); }
size_t strlen_chk_shim(const char *s, size_t len) { (void)len; return strlen(s); }
int vsprintf_chk_shim(char *buf, int flags, size_t len, const char *fmt, va_list va) { (void)flags; (void)len; return vsprintf(buf, fmt, va); }
int vsnprintf_chk_shim(char *buf, size_t max, int flags, size_t len, const char *fmt, va_list va) { (void)flags; (void)len; return vsnprintf(buf, max, fmt, va); }
ssize_t read_chk_shim(int fd, void *buf, size_t n, size_t len) { (void)len; return read(fd, buf, n); }
void fd_set_chk_shim(int fd, void *set, size_t size) { (void)fd; (void)set; (void)size; }

/* ---- odds and ends -------------------------------------------------------- */

int system_property_get_shim(const char *name, char *value) { (void)name; value[0] = 0; return 0; }

void android_log_assert_shim(const char *cond, const char *tag, const char *fmt, ...) {
	char text[512] = "";
	if (fmt) {
		va_list va;
		va_start(va, fmt);
		vsnprintf(text, sizeof(text), fmt, va);
		va_end(va);
	}
	plat_fatal("The game stopped on an internal check.\n\n%s: %s %s", tag ? tag : "", cond ? cond : "", text);
}

int posix_memalign_shim(void **out, size_t align, size_t size) {
	*out = memalign(align, size);
	return *out ? 0 : ENOMEM;
}

int strerror_r_shim(int err, char *buf, size_t len) {
	snprintf(buf, len, "%s", strerror(err));
	return 0;
}

int nanosleep_shim(const int32_t *req, int32_t *rem) {
	plat_sleep_us((uint64_t)req[0] * 1000000 + req[1] / 1000);
	if (rem)
		rem[0] = rem[1] = 0;
	return 0;
}

/* Only gettid is asked for, by the C++ library's recursive mutex. */
long syscall_shim(long number) {
	if (number == 224) {
		pthread_t t = pthread_self();
		uint32_t v;
		memcpy(&v, &t, sizeof(v));
		return v;
	}
	plat_log("syscall %ld is not provided\n", number);
	errno = ENOSYS;
	return -1;
}

/* ---- locales: there is only "C" ------------------------------------------- */

static int the_locale;
void *newlocale_shim(int mask, const char *name, void *base) { (void)mask; (void)name; (void)base; return &the_locale; }
void *uselocale_shim(void *loc) { (void)loc; return &the_locale; }
void freelocale_shim(void *loc) { (void)loc; }

long long strtoll_l_shim(const char *s, char **end, int base, void *loc) { (void)loc; return strtoll(s, end, base); }
unsigned long long strtoull_l_shim(const char *s, char **end, int base, void *loc) { (void)loc; return strtoull(s, end, base); }
/* long double is double on this ABI */
SFP double strtold_l_shim(const char *s, char **end, void *loc) { (void)loc; return strtod(s, end); }

/* ---- multibyte: bionic's mbstate_t is smaller than the local one, so the
 * caller's is left alone and the library's own state is used ------------- */

size_t mbrtowc_shim(wchar_t *out, const char *s, size_t n, void *ps) { (void)ps; return mbrtowc(out, s, n, NULL); }
size_t mbrlen_shim(const char *s, size_t n, void *ps) { (void)ps; return mbrlen(s, n, NULL); }
size_t wcrtomb_shim(char *s, wchar_t wc, void *ps) { (void)ps; return wcrtomb(s, wc, NULL); }
size_t mbsrtowcs_shim(wchar_t *dst, const char **src, size_t len, void *ps) { (void)ps; return mbsrtowcs(dst, src, len, NULL); }
size_t mbsnrtowcs_shim(wchar_t *dst, const char **src, size_t nms, size_t len, void *ps) { (void)ps; return mbsnrtowcs(dst, src, nms, len, NULL); }
size_t wcsnrtombs_shim(char *dst, const wchar_t **src, size_t nwc, size_t len, void *ps) { (void)ps; return wcsnrtombs(dst, src, nwc, len, NULL); }

/* ---- floats in core registers --------------------------------------------- */

SFP float ceilf_sfp(float x) { return ceilf(x); }
SFP float logf_sfp(float x) { return logf(x); }
SFP float rintf_sfp(float x) { return rintf(x); }
SFP float exp2f_sfp(float x) { return exp2f(x); }
SFP float ldexpf_sfp(float x, int e) { return ldexpf(x, e); }
SFP void sincosf_sfp(float x, float *s, float *c) { *s = sinf(x); *c = cosf(x); }
SFP void sincos_sfp(double x, double *s, double *c) { *s = sin(x); *c = cos(x); }
SFP double atof_sfp(const char *s) { return atof(s); }
SFP double wcstod_sfp(const wchar_t *s, wchar_t **end) { return wcstod(s, end); }
SFP float wcstof_sfp(const wchar_t *s, wchar_t **end) { return wcstof(s, end); }
