#include "task/task.h"
#include <kernel/asmutils.h>
#include <string.h>
#include <task/scheduler.h>

proc_t kernel_proc;

void init_processes(void) {
  memset(&kernel_proc, 0, sizeof(kernel_proc));
  kernel_proc.id = 0;
  kernel_proc.cr3 =
      read_cr3() & ~0xFFF; // low 12 bits are flags (PWT/PCD), not address
}
