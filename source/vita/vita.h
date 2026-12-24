#ifndef GS_VITA_H
#define GS_VITA_H

#define DATA_PATH "ux0:data/grannysmith"
#define SO_NAME "lib/armeabi-v7a/libgrannysmith.so"

void vita_log_open(void);
void vita_input_init(void);
void vita_fatal_dialog(const char *text) __attribute__((noreturn));

#endif
