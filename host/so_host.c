/*
 * so_host.c -- minimal ELF loader for the Linux/qemu test harness.  The Vita
 * build uses so_util instead; this one only has to be good enough to run the
 * same library under qemu-arm.
 */
#include <elf.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "so_host.h"
#include "../source/shim/shim.h"

static uint8_t *base;
static Elf32_Sym *dynsym;
static const char *dynstr;
static int num_sym;
static Elf32_Rel *rel[2];
static int num_rel[2];
static void (**init_array)(void);
static int num_init;
static uintptr_t exidx_base;
static int exidx_count;

static void unresolved(void) {
	fprintf(stderr, "FATAL: call to unresolved import\n");
	abort();
}

void plat_module_exidx(uintptr_t *b, int *count) {
	*b = exidx_base;
	*count = exidx_count;
}

uintptr_t so_host_symbol(const char *name) {
	for (int i = 0; i < num_sym; i++)
		if (dynsym[i].st_shndx != SHN_UNDEF && !strcmp(dynstr + dynsym[i].st_name, name))
			return (uintptr_t)base + dynsym[i].st_value;
	return 0;
}

uintptr_t so_host_base(void) { return (uintptr_t)base; }

static uintptr_t lookup_import(const char *name) {
	for (int i = 0; i < shim_symbols_count; i++)
		if (!strcmp(shim_symbols[i].symbol, name))
			return shim_symbols[i].func;
	for (int i = 0; i < gl_symbols_count; i++)
		if (!strcmp(gl_symbols[i].symbol, name))
			return gl_symbols[i].func;
	return 0;
}

int so_host_load(const void *image, size_t size) {
	const Elf32_Ehdr *eh = image;
	const Elf32_Phdr *ph = (const void *)((const uint8_t *)image + eh->e_phoff);
	uint32_t top = 0;
	const Elf32_Dyn *dyn = NULL;
	(void)size;

	for (int i = 0; i < eh->e_phnum; i++)
		if (ph[i].p_type == PT_LOAD && ph[i].p_vaddr + ph[i].p_memsz > top)
			top = ph[i].p_vaddr + ph[i].p_memsz;
	top = (top + 0xfff) & ~0xfffu;

	base = mmap(NULL, top, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (base == MAP_FAILED)
		return -1;

	for (int i = 0; i < eh->e_phnum; i++) {
		if (ph[i].p_type == PT_LOAD)
			memcpy(base + ph[i].p_vaddr, (const uint8_t *)image + ph[i].p_offset, ph[i].p_filesz);
		else if (ph[i].p_type == PT_DYNAMIC)
			dyn = (const void *)(base + ph[i].p_vaddr);
		else if (ph[i].p_type == PT_ARM_EXIDX) {
			exidx_base = (uintptr_t)base + ph[i].p_vaddr;
			exidx_count = ph[i].p_memsz / 8;
		}
	}
	if (!dyn)
		return -1;

	const uint32_t *hash = NULL, *gnu_hash = NULL;
	for (; dyn->d_tag != DT_NULL; dyn++) {
		switch (dyn->d_tag) {
		case DT_SYMTAB: dynsym = (void *)(base + dyn->d_un.d_ptr); break;
		case DT_STRTAB: dynstr = (void *)(base + dyn->d_un.d_ptr); break;
		case DT_HASH: hash = (void *)(base + dyn->d_un.d_ptr); break;
		case 0x6ffffef5: gnu_hash = (void *)(base + dyn->d_un.d_ptr); break; /* DT_GNU_HASH */
		case DT_REL: rel[0] = (void *)(base + dyn->d_un.d_ptr); break;
		case DT_RELSZ: num_rel[0] = dyn->d_un.d_val / sizeof(Elf32_Rel); break;
		case DT_JMPREL: rel[1] = (void *)(base + dyn->d_un.d_ptr); break;
		case DT_PLTRELSZ: num_rel[1] = dyn->d_un.d_val / sizeof(Elf32_Rel); break;
		case DT_INIT_ARRAY: init_array = (void *)(base + dyn->d_un.d_ptr); break;
		case DT_INIT_ARRAYSZ: num_init = dyn->d_un.d_val / 4; break;
		}
	}
	num_sym = hash ? hash[1] : 0;
	if (!hash && gnu_hash) {
		/* Newer libraries only have the GNU table, which does not say how
		 * many symbols there are: follow the last chain to its end. */
		uint32_t nbuckets = gnu_hash[0], first = gnu_hash[1], bloom = gnu_hash[2];
		const uint32_t *buckets = gnu_hash + 4 + bloom, *chain = buckets + nbuckets;
		uint32_t last = 0;
		for (uint32_t i = 0; i < nbuckets; i++)
			if (buckets[i] > last)
				last = buckets[i];
		if (last >= first)
			while (!(chain[last - first] & 1))
				last++;
		num_sym = last + 1;
	}

	int missing = 0;
	for (int t = 0; t < 2; t++) {
		for (int i = 0; i < num_rel[t]; i++) {
			uint32_t *where = (uint32_t *)(base + rel[t][i].r_offset);
			int type = ELF32_R_TYPE(rel[t][i].r_info);
			const Elf32_Sym *sym = &dynsym[ELF32_R_SYM(rel[t][i].r_info)];
			uintptr_t value = 0;

			if (type == R_ARM_RELATIVE) {
				*where += (uintptr_t)base;
				continue;
			}
			if (sym->st_shndx != SHN_UNDEF) {
				value = (uintptr_t)base + sym->st_value;
			} else {
				const char *name = dynstr + sym->st_name;
				value = lookup_import(name);
				if (!value) {
					if (ELF32_ST_BIND(sym->st_info) != STB_WEAK) {
						fprintf(stderr, "unresolved import: %s\n", name);
						missing++;
					}
					value = (uintptr_t)unresolved;
				}
			}
			switch (type) {
			case R_ARM_ABS32: *where += value; break;
			case R_ARM_GLOB_DAT:
			case R_ARM_JUMP_SLOT: *where = value; break;
			default:
				fprintf(stderr, "unhandled relocation type %d\n", type);
				return -1;
			}
		}
	}
	__builtin___clear_cache((char *)base, (char *)base + top);
	return missing;
}

void so_host_init(void) {
	for (int i = 0; i < num_init; i++)
		if (init_array[i] && (uintptr_t)init_array[i] != 0xffffffff)
			init_array[i]();
}
