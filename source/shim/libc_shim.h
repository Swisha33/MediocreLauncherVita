#ifndef GS_LIBC_SHIM_H
#define GS_LIBC_SHIM_H
#include <stdint.h>
extern uint8_t bionic_sF[];
extern void *bionic_stdin, *bionic_stdout, *bionic_stderr;
extern const char *bionic_ctype;
extern const short *bionic_tolower_tab;
extern const short *bionic_toupper_tab;
void libc_shim_init(void);
#endif
