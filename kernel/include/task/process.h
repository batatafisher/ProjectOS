#ifndef _TASK_PROCESS_H
#define _TASK_PROCESS_H

#include <fs/vfs.h>
#include <stdint.h>
#include <task/task.h>

#define MAX_FILES 16
#define MAX_PROCESSES 32
#define MAX_CHILDREN 8
#define MAX_PATH 256

typedef enum { PROC_RUNNING, PROC_READY, PROC_BLOCKED, PROC_ZOMBIE } p_state;

typedef struct proc {
  struct vfs_file *fds[MAX_FILES];
  uint32_t cr3;
  struct proc *parent;
  struct proc *children[MAX_CHILDREN];
  p_state state;
  wait_queue_t wait_queue;
  char cwd[MAX_PATH];
  int exit_status;
  uint32_t user_stack_cursor;
  uint32_t active_tasks;
  uint32_t id;
} proc_t;

extern proc_t *processes[MAX_PROCESSES];
extern proc_t *kernel_proc;
extern proc_t *current_proc;

void init_processes(void);
proc_t *create_process_32(uint32_t cr3, vfs_file_t **fds);
void new_user_stack(proc_t *owner, task_t *task);

#endif
