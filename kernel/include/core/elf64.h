#ifndef MYOS_ELF64_H
#define MYOS_ELF64_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <core/process.h>

#define ELF_MAGIC0 0x7Fu
#define ELF_MAGIC1 'E'
#define ELF_MAGIC2 'L'
#define ELF_MAGIC3 'F'

#define ELFCLASS64  2u
#define ELFDATA2LSB 1u
#define ET_EXEC     2u
#define ET_DYN      3u
#define EM_X86_64   62u

#define PT_NULL 0u
#define PT_LOAD 1u

#define PF_X (1u << 0)
#define PF_W (1u << 1)
#define PF_R (1u << 2)

typedef struct {
    uint8_t  e_ident[16];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} __attribute__((packed)) Elf64_Ehdr;

typedef struct {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} __attribute__((packed)) Elf64_Phdr;

bool elf64_validate(const void *image, size_t size);
bool elf64_load_into_address_space(
    const void *image,
    size_t size,
    uint64_t pml4_phys,
    uint64_t *out_entry,
    uint64_t *out_brk
);
pid_t elf64_spawn(const char *name, const void *image, size_t size);

#endif
