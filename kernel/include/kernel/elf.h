#ifndef _KERNEL_ELF_H
#define _KERNEL_ELF_H

#include <stdint.h>
typedef struct elf_exec {
  uint32_t entry;
  uint32_t cr3;
} elf_exec_t;

elf_exec_t elf32_load(int fd);
void elf32h_read(int fd);

#endif
