#ifndef SO_HOST_H
#define SO_HOST_H
#include <stdint.h>
#include <stddef.h>
int so_host_load(const void *image, size_t size);
void so_host_init(void);
uintptr_t so_host_symbol(const char *name);
uintptr_t so_host_base(void);
#endif
