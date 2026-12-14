#include "arch/i386/gdt.h"
#include "task/process.h"
#include <kernel/asmutils.h>
#include <kernel/gdt.h>
#include <kernel/mmu.h>
#include <kernel/panic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <task/scheduler.h>
#include <task/task.h>

static int last_index = 0;

void init_scheduler(task_t *boot) {
  boot->owner = kernel_proc;
  boot->state = TASK_RUNNING;
  boot->time_slice = TIME_SLICE;
  boot->remaining_time = TIME_SLICE;
  current_task = boot;
  idle_task = boot;
}

void check_stack() {

  if (!current_task || current_task->state != TASK_RUNNING ||
      current_task == idle_task) {

    return; // no task was running, so nothing to check
  }
  if (memcmp(
          ((char *)current_task->stack + (STACK_PADDING - sizeof(stack_guard))),
          &stack_guard, sizeof(stack_guard)) != 0)
    kerror("task number %d currupted stack", current_task->id);
}

void reap_zombies(task_t *current) {
  for (int i = 0; i < MAX_TASKS; i++) {
    if (tasks[i] && tasks[i] != idle_task && tasks[i]->state == TASK_ZOMBIE) {
      task_t *zombie = tasks[i];
      if (zombie == current)
        continue; // don't reap the task that is currently running. trust me
                  // bro, this is a good idea
      tasks[i] = NULL;
      kfree(zombie->stack);
      kfree(zombie);
    }
  }
}

void schedule(void) {
  uint32_t flags = irq_save();
  task_t *prev = current_task;

  check_stack();

  reap_zombies(prev);

  if (prev->state == TASK_RUNNING)
    prev->state = TASK_READY; // it competes again, at the end

  task_t *next = NULL;
  for (int n = 1; n <= MAX_TASKS; n++) {
    int i = (last_index + n) % MAX_TASKS;
    if (tasks[i] && tasks[i]->state == TASK_READY) {
      next = tasks[i];
      last_index = i;
      break;
    }
  }
  if (!next)
    next = idle_task; // nothing ready: idle

  if (next->owner != NULL && next->owner != current_proc) {
    current_proc = next->owner;
    load_cr3(current_proc->cr3);
  }

  next->state = TASK_RUNNING;
  next->remaining_time = next->time_slice;
  if (next != prev) {

    current_task = next;
    if (next != idle_task && next->stack_top)
      set_kernel_stack((uint32_t)next->stack_top);
    context_switch(&prev->esp,
                   next->esp); // resumes here when prev runs again
  }
  irq_restore(flags);
}

void wait(wait_queue_t *q) {
  int flags = irq_save();
  current_task->next = NULL;
  if (!q->tail) {
    q->head = q->tail = current_task;
  } else {
    q->tail->next = current_task;
    q->tail = current_task;
  }
  current_task->state = TASK_BLOCKED;
  schedule();
  irq_restore(flags);
}

void wait_task(int tid) {
  int flags = irq_save();
  if (tid < 0 || tid >= MAX_TASKS) {
    irq_restore(flags);
    return;
  }
  if (tasks[tid] == NULL || tasks[tid]->state == TASK_ZOMBIE) {
    irq_restore(flags);
    return;
  }
  current_task->next = NULL;
  wait_queue_t *q = &tasks[tid]->sleep_queue;
  if (!q->tail) {
    q->head = q->tail = current_task;
  } else {
    q->tail->next = current_task;
    q->tail = current_task;
  }
  current_task->state = TASK_BLOCKED;
  schedule();
  irq_restore(flags);
}

void wake_all(wait_queue_t *q) {
  int flags = irq_save();
  while (q->head) {
    task_t *t = q->head;
    q->head = t->next;
    t->next = NULL;
    t->state = TASK_READY;
  }
  q->tail = NULL;
  irq_restore(flags);
}
