#ifndef _ARCH_I386_REGISTERS_H
#define _ARCH_I386_REGISTERS_H

#include <stdint.h>
typedef struct {

  uint32_t ds;
  uint32_t edi;
  uint32_t esi;
  uint32_t ebp;
  uint32_t esp; // not usable i guess
  uint32_t ebx;
  uint32_t edx;
  uint32_t ecx;
  uint32_t eax;

  uint32_t eip;
  uint32_t cs;
  uint32_t eflags;

  uint32_t useresp;
  uint32_t ss;
} registers_t;

#endif
