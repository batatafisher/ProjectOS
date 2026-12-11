#include "syscall.h"
#include "kernel/panic.h"
#include <kernel/syscall.h>
#include <sys/syscall.h>

void syscall_handler(registers_t *regs) {
  switch (regs->eax) {
  case SYS_READ:
    regs->eax = sys_read(regs->ebx, (void *)regs->ecx, regs->edx);
    break;
  case SYS_WRITE:
    regs->eax = sys_write(regs->ebx, (void *)regs->ecx, regs->edx);
    break;
  default:
    kerror("syscall handler got unexpected number %d", regs->eax);
    regs->eax = -1;
  }
  return;
}
