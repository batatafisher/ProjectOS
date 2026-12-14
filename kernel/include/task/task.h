#ifndef _TASK_TASK_H
#define _TASK_TASK_H

#include <stdint.h>

#define STACK_SIZE (16 * 1024) // 16KiB
#define TIME_SLICE 10
#define MAX_TASKS 20

#define STACK_PADDING 256

typedef enum { TASK_RUNNING, TASK_READY, TASK_BLOCKED, TASK_ZOMBIE } t_state;

typedef struct proc proc_t;

typedef struct task task_t;

typedef struct wait_queue {
  task_t *head;
  task_t *tail;
} wait_queue_t;

typedef struct task {
  uint32_t *stack;
  uint32_t *stack_top;
  uint32_t *esp;
  uint32_t stack_size;
  uint32_t user_stack_base;
  uint32_t user_stack_top;
  uint32_t user_stack_size;
  uint32_t id;
  void (*entry)(void *);
  void *args;
  t_state state;
  proc_t *owner;
  struct task *next;
  uint32_t time_slice;     // total time this task is allowed to run
  uint32_t remaining_time; // time in ms the task has if it's currently running
  wait_queue_t sleep_queue;
} task_t;

extern task_t *tasks[MAX_TASKS];
extern task_t *current_task;
extern task_t *idle_task;
extern const uint64_t stack_guard;

int alloc_slot(task_t *task);
int new_task(proc_t *process, void (*entry)(void *), void *args);
void exit_task();

#endif
