#include "../syscall.h"
#include "kernel/asmutils.h"
#include "task/process.h"
#include "task/task.h"
#include <kernel/elf.h>
#include <stdint.h>

// NOTE: not tested
int sys_exec(int fd, registers_t *trap_frame) {
  elf_exec_t elf;
  elf = elf32_load(fd);
  if (elf.entry == 0 && elf.cr3 == 0)
    return -1;
  uint32_t prev_cr3 = current_proc->cr3;
  uint32_t flags = irq_save();
  current_proc->cr3 = elf.cr3;
  load_cr3(current_proc->cr3);
  new_user_stack(current_proc, current_task);
  // address_space_destroy(prev_cr3);
  irq_restore(flags);
  trap_frame->eip = elf.entry;
  trap_frame->useresp = current_task->user_stack_top &
                        ~0xFF; // 16 bytes aligned user stack address
  trap_frame->cs = 0x1B;       // user code
  trap_frame->ss = 0x23;       // user data
  trap_frame->ds = 0x23;
  trap_frame->eflags = 0x202;
  trap_frame->ebx = 0;
  trap_frame->ecx = 0;
  trap_frame->edx = 0;
  trap_frame->esi = 0;
  trap_frame->edi = 0;
  trap_frame->ebp = 0;
  return 0;
}
