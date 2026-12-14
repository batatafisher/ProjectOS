#include "syscall.h"
#include "kernel/panic.h"
#include <kernel/syscall.h>
#include <sys/syscall.h>

void syscall_handler(registers_t *regs) {
  switch (regs->eax) {
  case SYS_EXIT:
    sys_exit(regs->ebx);
    break;
  case SYS_READ:
    regs->eax = sys_read(regs->ebx, (void *)regs->ecx, regs->edx);
    break;
  case SYS_WRITE:
    regs->eax = sys_write(regs->ebx, (void *)regs->ecx, regs->edx);
    break;
  case SYS_CLOSE:
    regs->eax = sys_close(regs->ebx);
    break;
  case SYS_OPEN:
    regs->eax = sys_open((void *)regs->ebx, regs->ecx);
    break;
  case SYS_LSEEK:
    if ((regs->cs & 3) == 3) {
      if (!regs->edi) {
        regs->eax = -1;
        break;
      }
      if ((uintptr_t)regs->edi >= KERNEL_VMA ||
          (uintptr_t)regs->edi + sizeof(off_t) > KERNEL_VMA) {
        regs->eax = -1;
        break;
      }
    }
    regs->eax = sys_lseek(regs->ebx, regs->ecx, regs->edx, regs->esi,
                          (void *)regs->edi);
    break;
  case SYS_EXEC:
    regs->eax = sys_exec(regs->ebx, regs);
    break;
  default:
    kerror("syscall handler got unexpected number %d", regs->eax); // for now
    regs->eax = -1;
  }
  return;
}
