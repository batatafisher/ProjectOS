#include "../syscall.h"
#include "arch/i386/arch.h"
#include "kernel/asmutils.h"
#include <fs/vfs.h>
#include <kernel/mmu.h>
#include <stdint.h>
#include <task/process.h>
#include <task/scheduler.h>
#include <task/task.h>

void sys_exit(int status) {
  uint32_t user_stack_top = current_task->user_stack_top;
  size_t pages_to_free = current_task->user_stack_size;
  user_stack_top -= PAGE_SIZE;
  while (pages_to_free >= PAGE_SIZE) {
    unmap_page((uint32_t *)user_stack_top);
    pages_to_free -= PAGE_SIZE;
    user_stack_top -= PAGE_SIZE;
  }

  uint32_t flags = irq_save();
  current_proc->active_tasks--;
  if (current_proc->active_tasks <= 0) {
    current_proc->state = PROC_ZOMBIE;
    irq_restore(flags);
    for (int i = 0; i < MAX_FILES; i++) {
      if (current_proc->fds[i] != 0)
        close(i);
    }
    current_proc->exit_status = status;
    wake_all(&current_proc->wait_queue);
  }

  exit_task();
}
