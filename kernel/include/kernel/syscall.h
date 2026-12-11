#ifndef _KERNEL_SYSCALL_H
#define _KERNEL_SYSCALL_H

#include <arch/i386/registers.h>

void syscall_handler(registers_t *regs);

#endif
