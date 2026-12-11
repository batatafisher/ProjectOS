#include <arch/i386/faults_handler.h>
#include <kernel/idt.h>
#include <stdint.h>
#include <stdnoreturn.h>

#define IDT_MAX_DESCRIPTORS 256

static bool vectors[IDT_MAX_DESCRIPTORS];

extern void *isr_stub_table[];
extern void isr128(void);

__attribute__((aligned(0x10))) static idt_entry_t
    idt[256]; // Create an array of IDT entries; aligned for performance

static idtr_t idtr = {0x7ff, (uint32_t)&idt}; // Create an IDTR structure
//
void idt_set_descriptor(uint8_t vector, void *isr, uint8_t flags) {
  idt_entry_t *descriptor = &idt[vector];

  descriptor->isr_low = (uint32_t)isr & 0xFFFF;
  descriptor->kernel_cs = 0x08; // this value can be whatever offset your kernel
                                // code selector is in your GDT
  descriptor->attributes = flags;
  descriptor->isr_high = (uint32_t)isr >> 16;
  descriptor->reserved = 0;
}

void exception_handler(interrupt_frame_t *frame) {
  if (frame->interrupt_number == 14) {
    page_fault(frame);
  } else {
    general_fault_handler(frame);
  }
}

void init_idt() {
  idtr.base = (uintptr_t)&idt[0];
  idtr.limit = (uint16_t)sizeof(idt_entry_t) * IDT_MAX_DESCRIPTORS - 1;

  for (int vector = 0; vector < 48; vector++) {
    idt_set_descriptor(vector, isr_stub_table[vector], 0x8E);
    vectors[vector] = true;
  }

  // system calls
  idt_set_descriptor(0x80, (uint32_t *)isr128, 0xEE);

  __asm__ volatile("lidt %0" : : "m"(idtr)); // load the new IDT
}
