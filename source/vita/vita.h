#ifndef GS_VITA_H
#define GS_VITA_H

/* APKs go here; each game keeps its saves in a folder of its own inside. */
#define DATA_ROOT "ux0:data/mediocre"

void vita_log_open(void);
void vita_input_init(void);
/* update.c: offer a newer launcher if the releases have one */
void vita_update(void);
void vita_fatal_dialog(const char *text) __attribute__((noreturn));

#endif
