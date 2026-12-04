#include "fs/vfs.h"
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
  for (int i = 0; i < MAX_PROCESSES; i++) {
    if (processes[i] == NULL) {
      proc->id = i;
      processes[i] = proc;
      return i;
    }
  }
  return -1; // no more slots available
}

void init_processes(void) {
  kernel_proc = kmalloc(sizeof(proc_t));
  if (!kernel_proc)
    kerror("no space for kernel process");
  memset(kernel_proc, 0, sizeof(proc_t));
  kernel_proc->id = alloc_process_slot(kernel_proc);
  if (kernel_proc->id < 0)
    kerror("no slots available for kernel process");
  kernel_proc->cr3 =
      read_cr3() & ~0xFFF; // low 12 bits are flags (PWT/PCD), not address
  current_proc = kernel_proc;
}

proc_t *create_process_32(uint32_t cr3, vfs_file_t **fds) {
  proc_t *proc = kmalloc(sizeof(proc_t));
  if (!proc)
    return NULL;

  memset(proc, 0, sizeof(proc_t));

  proc->cr3 = cr3 & ~0xFFF;

  if (fds) {
    for (int i = 0; i < MAX_FILES; i++) {
      proc->fds[i] = fds[i];
      if (proc->fds[i])
        proc->fds[i]->refcount++;
    }
  }

  int id = alloc_process_slot(proc);
  if (id < 0) {
    kfree(proc);
    return NULL;
  }

  proc->id = id;
  return proc;
}
