#include "fs/vfs.h"
#include <fs/pipe.h>
#include <kernel/asmutils.h>
#include <kernel/mmu.h>
#include <kernel/panic.h>
#include <stdint.h>
#include <string.h>
#include <task/process.h>

proc_t *processes[MAX_PROCESSES];
proc_t *kernel_proc;
proc_t *current_proc;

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

  proc->id = id;
  return proc;
}

void init_processes(void) {
  kernel_proc = create_process_32(read_cr3(), NULL);
  current_proc = kernel_proc;
}
