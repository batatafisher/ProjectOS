#include <kernel/asmutils.h>
#include <kernel/panic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <task/scheduler.h>
#include <task/task.h>

static int last_index = 0;

void init_scheduler(task_t *boot) {
  boot->parent = &kernel_proc;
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

void schedule(void) {
  uint32_t flags = irq_save();
  task_t *prev = current_task;

  check_stack();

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

  next->state = TASK_RUNNING;
  next->remaining_time = next->time_slice;
  if (next != prev) {
    current_task = next;
    context_switch(&prev->esp, next->esp); // resumes here when prev runs again
  }
  irq_restore(flags);
}
