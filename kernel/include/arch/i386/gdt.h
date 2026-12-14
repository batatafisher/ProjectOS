#ifndef _ARCH_I386_GDT_H
#define _ARCH_I386_GDT_H

#include <stdint.h>
typedef struct __attribute__((packed)) tss {
  uint32_t prev_tss;
  uint32_t esp0;
  uint32_t ss0;
  uint32_t esp1;
  uint32_t ss1;
  uint32_t esp2;
  uint32_t ss2;
  uint32_t hrd_cntx_sth[18];
  uint16_t trap;
  uint16_t iomap_base;
} tss_t;

_Static_assert(sizeof(struct tss) == 104, "Bad tss size");

struct GDT {
  uint32_t base;       // Base address of the segment
  uint32_t limit;      // Limit of the segment
  uint8_t access_byte; // Access byte (type, privilege level, present)
  uint8_t flags;       // Flags (granularity, size, etc.)
};

void init_gdt();
void set_kernel_stack(uint32_t esp0);

#endif
