#include "arch/i386/arch.h"
#include "fs/vfs.h"
#include "task/task.h"
#include <fs/pipe.h>
#include <kernel/asmutils.h>
#include <kernel/mmu.h>
#include <kernel/panic.h>
#include <stddef.h>
#include <stdint.h>
#include <task/process.h>

proc_t *processes[MAX_PROCESSES];
proc_t *kernel_proc;
proc_t *current_proc;

#define USER_STACK_SIZE 0x4000

int alloc_process_slot(proc_t *proc) {
  int flags = irq_save();
  for (int i = 0; i < MAX_PROCESSES; i++) {
    if (processes[i] == NULL) {
      proc->id = i;
      processes[i] = proc;
      irq_restore(flags);
      return i;
    }
  }
  irq_restore(flags);
  return -1; // no more slots available
}

void new_user_stack(proc_t *owner, task_t *task) {
  if (!owner || !task)
    kerror("call of function \"new_user_stack\" with invalid arguments");

  uint32_t flags = irq_save();

  uint32_t current_cr3 = read_cr3();
  load_cr3(owner->cr3);

  uint32_t user_stack_top = owner->user_stack_cursor;
  task->user_stack_top = user_stack_top;
  user_stack_top -= PAGE_SIZE; // leave one page unmapped starting from the base
                               // address of the one under it
  size_t pages_to_map = USER_STACK_SIZE; // user stack size is page alligned
  while (pages_to_map != 0) {
    uint32_t *paddr = pmm_alloc_page();
    if (!paddr)
      kerror("out of memory");
    map_page(paddr, (uint32_t *)user_stack_top,
             0x6); // map page already set 0x1 flag
    pages_to_map -= PAGE_SIZE;
    user_stack_top -= PAGE_SIZE;
  }
  owner->user_stack_cursor = user_stack_top;
  task->user_stack_base = user_stack_top + PAGE_SIZE;
  task->user_stack_size = USER_STACK_SIZE;

  load_cr3(current_cr3);
  irq_restore(flags);
}

proc_t *create_process_32(uint32_t cr3, vfs_file_t **fds) {
  proc_t *proc = kcalloc(1, sizeof(proc_t));
  if (!proc)
    return NULL;

  proc->cr3 = cr3 & ~0xFFF;

  int id = alloc_process_slot(proc);
  if (id < 0) {
    kfree(proc);
    return NULL;
  }

  for (int i = 0; i < MAX_FILES; i++) {
    vfs_file_t *f = fds ? fds[i] : NULL;
    if (!f && i < 3)
      f = console_file(i);
    if (f) {
      proc->fds[i] = f;
      f->refcount++;
    }
  }

  proc->state = PROC_RUNNING;
  proc->user_stack_cursor = KERNEL_VMA - PAGE_SIZE;

  proc->id = id;
  return proc;
}

proc_t *create_user_process32(uint32_t cr3, vfs_file_t **fds) {
  proc_t *proc = kcalloc(1, sizeof(proc_t));
  if (!proc)
    return NULL;

  proc->cr3 = cr3 & ~0xFFF;

  int id = alloc_process_slot(proc);
  if (id < 0) {
    kfree(proc);
    return NULL;
  }

  for (int i = 0; i < MAX_FILES; i++) {
    vfs_file_t *f = fds ? fds[i] : NULL;
    if (!f && i < 3)
      f = console_file(i);
    if (f) {
      proc->fds[i] = f;
      f->refcount++;
    }
  }

  proc->state = PROC_RUNNING;
  proc->user_stack_cursor = KERNEL_VMA - PAGE_SIZE;

  proc->id = id;
  return proc;
}

int kfork() { task_t *task = current_task; }

void init_processes(void) {
  kernel_proc = create_process_32(read_cr3(), NULL);
  current_proc = kernel_proc;
}
