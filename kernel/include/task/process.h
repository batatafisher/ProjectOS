#ifndef _TASK_PROCESS_H
#define _TASK_PROCESS_H

#include <stdint.h>

#define MAX_FILES 16
#define MAX_PROCESSES 32

typedef struct {
  struct vfs_file *fds[MAX_FILES];
  uint32_t cr3;
  uint32_t id;
} proc_t;

extern proc_t *processes[MAX_PROCESSES];
extern proc_t *kernel_proc;
extern proc_t *current_proc;

void init_processes(void);

#endif
