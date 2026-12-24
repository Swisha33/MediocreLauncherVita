/*
 * dynlib.c -- what the game's imports resolve to.
 *
 * Functions whose arguments and data layouts match the local libc are passed
 * through as they are.  Anything touching a bionic structure, a float in a
 * register, or the outside world goes to a shim.
 */
#include <ctype.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>
#include <locale.h>
#include <time.h>

#include "shim.h"
#include "libc_shim.h"

/* ---- soft-float entry points for libm ----------------------------------- */

#define M1(name) static SFP double name##_sfp(double x) { return name(x); }
#define M1F(name) static SFP float name##_sfp(float x) { return name(x); }
#define M2(name) static SFP double name##_sfp(double x, double y) { return name(x, y); }
#define M2F(name) static SFP float name##_sfp(float x, float y) { return name(x, y); }

M1(acos) M1(asin) M1(atan) M1(ceil) M1(cos) M1(cosh) M1(exp) M1(floor) M1(log) M1(log10)
M1(rint) M1(sin) M1(sinh) M1(sqrt) M1(tan) M1(tanh)
M1F(acosf) M1F(asinf) M1F(cosf) M1F(expf) M1F(floorf) M1F(log10f) M1F(sinf) M1F(sqrtf) M1F(tanf)
M2(atan2) M2(fmod) M2(pow)
M2F(atan2f) M2F(powf) M2F(fmodf)

static SFP double frexp_sfp(double x, int *e) { return frexp(x, e); }
static SFP double ldexp_sfp(double x, int e) { return ldexp(x, e); }
static SFP double modf_sfp(double x, double *i) { return modf(x, i); }
static SFP double strtod_sfp(const char *s, char **end) { return strtod(s, end); }

/* ---- prototypes for the shims ------------------------------------------- */

#define DECL(name) extern void name(void);
DECL(fopen_shim) DECL(fdopen_shim) DECL(tmpfile_shim) DECL(freopen_shim) DECL(fclose_shim) DECL(fread_shim)
DECL(fseek_shim) DECL(ftell_shim) DECL(fflush_shim) DECL(ferror_shim) DECL(fgets_shim) DECL(getc_shim)
DECL(ungetc_shim) DECL(setvbuf_shim) DECL(fgetpos_shim) DECL(fsetpos_shim) DECL(fwrite_shim) DECL(fputs_shim)
DECL(fputc_shim) DECL(fprintf_shim) DECL(fscanf_shim) DECL(printf_shim) DECL(vprintf_shim) DECL(puts_shim)
DECL(putchar_shim) DECL(srget_shim) DECL(swbuf_shim) DECL(tmpnam_shim) DECL(open_shim) DECL(fstat_shim)
DECL(dup_shim) DECL(lstat_shim) DECL(mkdir_shim) DECL(pread_shim) DECL(pwrite_shim) DECL(write_shim) DECL(fcntl_shim)
DECL(opendir_shim) DECL(readdir_shim) DECL(closedir_shim) DECL(mmap_shim) DECL(munmap_shim) DECL(time_shim)
DECL(gmtime_shim) DECL(localtime_shim) DECL(mktime_shim) DECL(difftime_shim) DECL(gettimeofday_shim)
DECL(clock_shim) DECL(usleep_shim) DECL(sysconf_shim) DECL(errno_shim) DECL(getenv_shim) DECL(system_shim)
DECL(getpid_shim) DECL(raise_shim) DECL(abort_shim) DECL(exit_shim) DECL(stack_chk_fail_shim)
DECL(pure_virtual_shim) DECL(ret0_shim) DECL(retm1_shim) DECL(getcwd_shim) DECL(atexit_shim)
DECL(cxa_finalize_shim) DECL(android_log_print_shim) DECL(find_exidx_shim) DECL(srand48_shim) DECL(lrand48_shim)

DECL(pthread_mutexattr_init_shim) DECL(pthread_mutexattr_settype_shim) DECL(pthread_mutex_init_shim)
DECL(pthread_mutex_destroy_shim) DECL(pthread_mutex_lock_shim) DECL(pthread_mutex_trylock_shim)
DECL(pthread_mutex_unlock_shim) DECL(pthread_cond_init_shim) DECL(pthread_cond_destroy_shim)
DECL(pthread_cond_broadcast_shim) DECL(pthread_cond_wait_shim) DECL(sem_init_shim) DECL(sem_destroy_shim)
DECL(sem_post_shim) DECL(sem_wait_shim) DECL(pthread_attr_init_shim) DECL(pthread_attr_setdetachstate_shim)
DECL(pthread_attr_setstacksize_shim) DECL(pthread_create_shim) DECL(pthread_self_shim)
DECL(pthread_key_create_shim) DECL(pthread_key_delete_shim) DECL(assert2_shim) DECL(cxa_atexit_shim)
DECL(dlopen_shim) DECL(dlsym_shim) DECL(dlclose_shim) DECL(pthread_getspecific_shim) DECL(pthread_setspecific_shim)
DECL(pthread_cleanup_push_shim) DECL(pthread_cleanup_pop_shim) DECL(sched_yield_shim)

DECL(feof_shim) DECL(clearerr_shim) DECL(vfprintf_shim) DECL(memcpy_chk_shim) DECL(strncpy_chk2_shim)
DECL(strchr_chk_shim) DECL(strlen_chk_shim) DECL(vsprintf_chk_shim) DECL(vsnprintf_chk_shim) DECL(read_chk_shim)
DECL(fd_set_chk_shim) DECL(system_property_get_shim) DECL(android_log_assert_shim) DECL(posix_memalign_shim)
DECL(strerror_r_shim) DECL(nanosleep_shim) DECL(syscall_shim) DECL(newlocale_shim) DECL(uselocale_shim)
DECL(freelocale_shim) DECL(strtoll_l_shim) DECL(strtoull_l_shim) DECL(strtold_l_shim) DECL(mbrtowc_shim)
DECL(mbrlen_shim) DECL(wcrtomb_shim) DECL(mbsrtowcs_shim) DECL(mbsnrtowcs_shim) DECL(wcsnrtombs_shim)
DECL(ceilf_sfp) DECL(logf_sfp) DECL(rintf_sfp) DECL(exp2f_sfp) DECL(ldexpf_sfp) DECL(sincosf_sfp) DECL(sincos_sfp)
DECL(atof_sfp) DECL(wcstod_sfp) DECL(wcstof_sfp)
DECL(pthread_mutexattr_destroy_shim) DECL(pthread_equal_shim) DECL(pthread_cond_signal_shim)
DECL(pthread_cond_timedwait_shim) DECL(pthread_join_shim) DECL(pthread_detach_shim) DECL(pthread_once_shim)
DECL(ALooper_forThread) DECL(ALooper_acquire) DECL(ALooper_release) DECL(ALooper_removeFd)
DECL(AAssetManager_fromJava) DECL(ANativeWindow_acquire) DECL(ANativeWindow_release)
DECL(ANativeWindow_fromSurface) DECL(ANativeWindow_getWidth) DECL(ANativeWindow_getHeight)
DECL(egl_DestroyContext) DECL(egl_Terminate)

DECL(AAssetManager_open) DECL(AAsset_close) DECL(AAsset_openFileDescriptor) DECL(AConfiguration_delete)
DECL(AConfiguration_fromAssetManager) DECL(AConfiguration_getCountry) DECL(AConfiguration_getLanguage)
DECL(AConfiguration_new) DECL(AInputEvent_getSource) DECL(AInputEvent_getType) DECL(AInputQueue_attachLooper)
DECL(AInputQueue_detachLooper) DECL(AInputQueue_finishEvent) DECL(AInputQueue_getEvent)
DECL(AInputQueue_preDispatchEvent) DECL(AKeyEvent_getAction) DECL(AKeyEvent_getKeyCode) DECL(ALooper_addFd)
DECL(ALooper_pollAll) DECL(ALooper_prepare) DECL(AMotionEvent_getAction) DECL(AMotionEvent_getPointerCount)
DECL(AMotionEvent_getPointerId) DECL(AMotionEvent_getX) DECL(AMotionEvent_getY)
DECL(ANativeWindow_setBuffersGeometry)

DECL(egl_ChooseConfig) DECL(egl_CreateContext) DECL(egl_CreateWindowSurface) DECL(egl_DestroySurface)
DECL(egl_GetConfigAttrib) DECL(egl_GetDisplay) DECL(egl_Initialize) DECL(egl_MakeCurrent)
DECL(egl_QuerySurface) DECL(egl_SwapBuffers) DECL(egl_SwapInterval)

DECL(slCreateEngine_shim)
DECL(gs_setjmp) DECL(gs_longjmp)

extern const void *SL_IID_BUFFERQUEUE, *SL_IID_ENGINE, *SL_IID_PLAY, *SL_IID_PLAYBACKRATE, *SL_IID_VOLUME;

static uintptr_t stack_chk_guard = 0x5a17c0de;

/* The C++ runtime inside the game supplies these itself when it needs them;
 * as imports they only show up weakly. */
static void cxa_noop(void) {}

#define F(name) { #name, (uintptr_t)&name }
#define S(name, target) { #name, (uintptr_t)&target }

const shim_symbol shim_symbols[] = {
	/* Android NDK */
	F(AAssetManager_open), F(AAsset_close), F(AAsset_openFileDescriptor), F(AConfiguration_delete),
	F(AConfiguration_fromAssetManager), F(AConfiguration_getCountry), F(AConfiguration_getLanguage),
	F(AConfiguration_new), F(AInputEvent_getSource), F(AInputEvent_getType), F(AInputQueue_attachLooper),
	F(AInputQueue_detachLooper), F(AInputQueue_finishEvent), F(AInputQueue_getEvent),
	F(AInputQueue_preDispatchEvent), F(AKeyEvent_getAction), F(AKeyEvent_getKeyCode), F(ALooper_addFd),
	F(ALooper_pollAll), F(ALooper_prepare), F(AMotionEvent_getAction), F(AMotionEvent_getPointerCount),
	F(AMotionEvent_getPointerId), F(AMotionEvent_getX), F(AMotionEvent_getY),
	F(ANativeWindow_setBuffersGeometry),
	F(ALooper_forThread), F(ALooper_acquire), F(ALooper_release), F(ALooper_removeFd), F(AAssetManager_fromJava),
	F(ANativeWindow_acquire), F(ANativeWindow_release), F(ANativeWindow_fromSurface), F(ANativeWindow_getWidth),
	F(ANativeWindow_getHeight), S(__android_log_assert, android_log_assert_shim),
	S(eglDestroyContext, egl_DestroyContext), S(eglTerminate, egl_Terminate),
	S(__android_log_print, android_log_print_shim),

	/* OpenSL ES */
	F(SL_IID_BUFFERQUEUE), F(SL_IID_ENGINE), F(SL_IID_PLAY), F(SL_IID_PLAYBACKRATE), F(SL_IID_VOLUME),
	S(slCreateEngine, slCreateEngine_shim),

	/* EGL */
	S(eglChooseConfig, egl_ChooseConfig), S(eglCreateContext, egl_CreateContext),
	S(eglCreateWindowSurface, egl_CreateWindowSurface), S(eglDestroySurface, egl_DestroySurface),
	S(eglGetConfigAttrib, egl_GetConfigAttrib), S(eglGetDisplay, egl_GetDisplay),
	S(eglInitialize, egl_Initialize), S(eglMakeCurrent, egl_MakeCurrent), S(eglQuerySurface, egl_QuerySurface),
	S(eglSwapBuffers, egl_SwapBuffers), S(eglSwapInterval, egl_SwapInterval),

	/* runtime */
	S(__aeabi_atexit, atexit_shim), S(__cxa_atexit, cxa_atexit_shim), S(__assert2, assert2_shim),
	S(dlopen, dlopen_shim), S(dlsym, dlsym_shim), S(dlclose, dlclose_shim), S(__cxa_finalize, cxa_finalize_shim), S(__cxa_pure_virtual, pure_virtual_shim),
	S(__cxa_begin_cleanup, cxa_noop), S(__cxa_call_unexpected, cxa_noop), S(__cxa_type_match, cxa_noop),
	S(__gnu_Unwind_Find_exidx, find_exidx_shim),
	S(__stack_chk_fail, stack_chk_fail_shim), S(__stack_chk_guard, stack_chk_guard),
	S(__errno, errno_shim),
	S(_ctype_, bionic_ctype), S(_tolower_tab_, bionic_tolower_tab), S(_toupper_tab_, bionic_toupper_tab),
	S(abort, abort_shim), S(exit, exit_shim), S(raise, raise_shim),
	S(setjmp, gs_setjmp), S(longjmp, gs_longjmp),
	S(getenv, getenv_shim), S(system, system_shim), S(getpid, getpid_shim), S(sysconf, sysconf_shim),
	S(getcwd, getcwd_shim),
	S(__register_atfork, ret0_shim), S(__system_property_get, system_property_get_shim),
	S(dl_unwind_find_exidx, find_exidx_shim), S(syscall, syscall_shim), S(nanosleep, nanosleep_shim),
	S(__memcpy_chk, memcpy_chk_shim), S(__strncpy_chk2, strncpy_chk2_shim), S(__strchr_chk, strchr_chk_shim),
	S(__strlen_chk, strlen_chk_shim), S(__vsprintf_chk, vsprintf_chk_shim), S(__vsnprintf_chk, vsnprintf_chk_shim),
	S(__read_chk, read_chk_shim), S(__write_chk, write_shim), S(__pread_chk, pread_shim), S(__pwrite_chk, pwrite_shim),
	S(__FD_SET_chk, fd_set_chk_shim),

	/* stdio */
	{ "__sF", (uintptr_t)bionic_sF },
	S(__srget, srget_shim), S(__swbuf, swbuf_shim),
	S(fopen, fopen_shim), S(fdopen, fdopen_shim), S(freopen, freopen_shim), S(tmpfile, tmpfile_shim),
	S(tmpnam, tmpnam_shim), S(fclose, fclose_shim), S(fread, fread_shim), S(fwrite, fwrite_shim),
	S(fseek, fseek_shim), S(ftell, ftell_shim), S(fgetpos, fgetpos_shim), S(fsetpos, fsetpos_shim),
	S(fflush, fflush_shim), S(ferror, ferror_shim), S(fgets, fgets_shim), S(fputs, fputs_shim),
	S(fputc, fputc_shim), S(putc, fputc_shim), S(getc, getc_shim), S(ungetc, ungetc_shim),
	S(setvbuf, setvbuf_shim), S(fprintf, fprintf_shim), S(fscanf, fscanf_shim), S(printf, printf_shim),
	S(vprintf, vprintf_shim), S(puts, puts_shim), S(putchar, putchar_shim),
	F(snprintf), F(sprintf), F(sscanf), F(vsnprintf), F(vsscanf), F(vasprintf),
	{ "stdin", (uintptr_t)&bionic_stdin }, { "stdout", (uintptr_t)&bionic_stdout }, { "stderr", (uintptr_t)&bionic_stderr },
	S(feof, feof_shim), S(clearerr, clearerr_shim), S(vfprintf, vfprintf_shim),

	/* files */
	S(open, open_shim), F(close), F(read), S(write, write_shim), F(lseek), S(pread, pread_shim),
	S(pwrite, pwrite_shim), S(fstat, fstat_shim), S(lstat, lstat_shim), S(stat, lstat_shim), F(ftruncate), S(dup, dup_shim),
	S(fcntl, fcntl_shim), S(mkdir, mkdir_shim), F(rmdir), F(remove), F(rename), F(unlink),
	S(opendir, opendir_shim), S(readdir, readdir_shim), S(closedir, closedir_shim),
	S(mmap, mmap_shim), S(munmap, munmap_shim), S(pipe, retm1_shim),

	/* network: the stats/banner/asset-server code paths all cope with failure */
	S(socket, retm1_shim), S(connect, retm1_shim), S(bind, retm1_shim), S(listen, retm1_shim),
	S(accept, retm1_shim), S(send, retm1_shim), S(sendto, retm1_shim), S(recvfrom, retm1_shim),
	S(select, retm1_shim), S(setsockopt, retm1_shim), S(shutdown, retm1_shim), S(getsockname, retm1_shim),
	S(getnameinfo, retm1_shim), S(gethostbyname, ret0_shim),

	/* memory and strings */
	F(malloc), F(free), F(realloc), F(memchr), F(memcmp), F(memcpy), F(memmove), F(memset),
	F(strcat), F(strchr), F(strcmp), F(strcoll), F(strcpy), F(strcspn), F(strerror), F(strlen),
	F(strncat), F(strncmp), F(strncpy), F(strpbrk), F(strrchr), F(strstr), F(strtoul), F(atoi), F(atoll),
	S(strtod, strtod_sfp), F(qsort), F(strftime), F(setlocale),
	F(isalpha), F(iscntrl), F(islower), F(isprint), F(ispunct), F(isspace), F(isupper), F(isxdigit),
	F(tolower), F(toupper),
	F(iswalpha), F(iswcntrl), F(iswdigit), F(iswlower), F(iswprint), F(iswpunct), F(iswspace), F(iswupper),
	F(iswxdigit), F(towlower), F(towupper), F(wcscmp), F(wcslen), F(wcsncpy), F(wmemcpy), F(wmemmove), F(wmemset),
	S(lrand48, lrand48_shim), S(srand48, srand48_shim), F(rand), F(srand),
	F(calloc), S(posix_memalign, posix_memalign_shim), F(strtol), F(strtoll), F(strtoull), F(strspn), F(strxfrm),
	S(strerror_r, strerror_r_shim), S(atof, atof_sfp), F(localeconv),
	S(newlocale, newlocale_shim), S(uselocale, uselocale_shim), S(freelocale, freelocale_shim),
	S(strtoll_l, strtoll_l_shim), S(strtoull_l, strtoull_l_shim), S(strtold_l, strtold_l_shim),
	F(wcscoll), F(wcsxfrm), F(btowc), F(wctob), F(mbtowc), F(wmemcmp), F(wmemchr), F(swprintf),
	F(wcstol), F(wcstoul), F(wcstoll), F(wcstoull), S(wcstod, wcstod_sfp), S(wcstof, wcstof_sfp),
	S(mbrtowc, mbrtowc_shim), S(mbrlen, mbrlen_shim), S(wcrtomb, wcrtomb_shim), S(mbsrtowcs, mbsrtowcs_shim),
	S(mbsnrtowcs, mbsnrtowcs_shim), S(wcsnrtombs, wcsnrtombs_shim),

	/* time */
	S(time, time_shim), S(gmtime, gmtime_shim), S(localtime, localtime_shim), S(mktime, mktime_shim),
	S(difftime, difftime_shim), S(gettimeofday, gettimeofday_shim), S(clock, clock_shim), S(usleep, usleep_shim),

	/* math */
	S(acos, acos_sfp), S(acosf, acosf_sfp), S(asin, asin_sfp), S(asinf, asinf_sfp), S(atan, atan_sfp),
	S(atan2, atan2_sfp), S(atan2f, atan2f_sfp), S(ceil, ceil_sfp), S(cos, cos_sfp), S(cosf, cosf_sfp),
	S(cosh, cosh_sfp), S(exp, exp_sfp), S(expf, expf_sfp), S(floor, floor_sfp), S(floorf, floorf_sfp),
	S(fmod, fmod_sfp), S(fmodf, fmodf_sfp), S(frexp, frexp_sfp), S(ldexp, ldexp_sfp), S(log, log_sfp), S(log10, log10_sfp),
	S(log10f, log10f_sfp), S(modf, modf_sfp), S(pow, pow_sfp), S(powf, powf_sfp), S(rint, rint_sfp),
	S(sin, sin_sfp), S(sinf, sinf_sfp), S(sinh, sinh_sfp), S(sqrt, sqrt_sfp), S(sqrtf, sqrtf_sfp),
	S(tan, tan_sfp), S(tanf, tanf_sfp), S(tanh, tanh_sfp),
	S(ceilf, ceilf_sfp), S(logf, logf_sfp), S(rintf, rintf_sfp), S(exp2f, exp2f_sfp), S(ldexpf, ldexpf_sfp),
	S(sincos, sincos_sfp), S(sincosf, sincosf_sfp),

	/* threads */
	S(pthread_attr_init, pthread_attr_init_shim), S(pthread_attr_setdetachstate, pthread_attr_setdetachstate_shim),
	S(pthread_attr_setstacksize, pthread_attr_setstacksize_shim), S(pthread_create, pthread_create_shim),
	S(pthread_self, pthread_self_shim), S(pthread_key_create, pthread_key_create_shim), S(pthread_key_delete, pthread_key_delete_shim),
	S(pthread_getspecific, pthread_getspecific_shim), S(pthread_setspecific, pthread_setspecific_shim),
	S(pthread_mutexattr_init, pthread_mutexattr_init_shim), S(pthread_mutexattr_settype, pthread_mutexattr_settype_shim),
	S(pthread_mutex_init, pthread_mutex_init_shim), S(pthread_mutex_destroy, pthread_mutex_destroy_shim),
	S(pthread_mutex_lock, pthread_mutex_lock_shim), S(pthread_mutex_trylock, pthread_mutex_trylock_shim),
	S(pthread_mutex_unlock, pthread_mutex_unlock_shim), S(pthread_cond_init, pthread_cond_init_shim),
	S(pthread_cond_destroy, pthread_cond_destroy_shim), S(pthread_cond_broadcast, pthread_cond_broadcast_shim),
	S(pthread_cond_wait, pthread_cond_wait_shim), S(__pthread_cleanup_push, pthread_cleanup_push_shim),
	S(__pthread_cleanup_pop, pthread_cleanup_pop_shim), S(sem_init, sem_init_shim), S(sem_destroy, sem_destroy_shim),
	S(sem_post, sem_post_shim), S(sem_wait, sem_wait_shim), S(sched_yield, sched_yield_shim),
	S(pthread_mutexattr_destroy, pthread_mutexattr_destroy_shim), S(pthread_equal, pthread_equal_shim),
	S(pthread_cond_signal, pthread_cond_signal_shim), S(pthread_cond_timedwait, pthread_cond_timedwait_shim),
	S(pthread_join, pthread_join_shim), S(pthread_detach, pthread_detach_shim), S(pthread_once, pthread_once_shim),
};

const int shim_symbols_count = sizeof(shim_symbols) / sizeof(shim_symbols[0]);
