#include <kernel/asmutils.h>
#include <kernel/mmu.h>
#include <kernel/panic.h>
#include <stdint.h>
#include <string.h>
#include <task/scheduler.h>
#include <task/task.h>

static uint32_t last_slot = 0;

task_t *tasks[MAX_TASKS];
task_t *current_task;
task_t *idle_task;

const uint64_t stack_guard = 0x10eab47c129ffac8;

void exit_task() {
  cli();
  current_task->state = TASK_ZOMBIE;
  wake_all(&current_task->sleep_queue);
  schedule();
  kerror("zombie task rescheduled");
}

int alloc_slot(task_t *task) {
  uint32_t flags = irq_save();
  for (int n = 0; n < MAX_TASKS; n++) {
    int i = (last_slot + 1 + n) % MAX_TASKS; // start after the last one used
    if (tasks[i] == NULL) {
      task->id = i;
      tasks[i] = task;
      last_slot = i;
      irq_restore(flags);
      return i;
    }
  }
  irq_restore(flags);
  return -1; // table full
}

static void task_trampoline(void) {
  sti();
  current_task->entry(current_task->args);
  exit_task(); // function ended therefor task ended
}

int new_task(proc_t *process, void (*entry)(void *), void *args) {
  task_t *task = (task_t *)kmalloc(sizeof(task_t));
  if (!task)
    kerror("no space for task");
  memset(task, 0, sizeof(task_t));

  task->stack_size = STACK_SIZE;
  task->stack = kmalloc(STACK_SIZE + sizeof(stack_guard) + STACK_PADDING);
  if (!task->stack)
    kerror("no space for task stack");
  memcpy(((char *)task->stack + (STACK_PADDING - sizeof(stack_guard))),
         &stack_guard, sizeof(stack_guard));
  task->owner = process;
  task->entry = entry;
  task->args = args;
  task->time_slice = TIME_SLICE;
  task->remaining_time = task->time_slice;

  uint32_t *sp = (uint32_t *)(((uint32_t)task->stack + STACK_SIZE +
                               sizeof(stack_guard) + STACK_PADDING) &
                              ~0xF);
  *--sp = 0;
  *--sp = (uint32_t)task_trampoline; // ret in context switch land here
  *--sp = 0;                         // ebp
  *--sp = 0;                         // ebx
  *--sp = 0;                         // esi
  *--sp = 0;                         // edi
  task->esp = sp;
  task->state = TASK_READY;

  int id = alloc_slot(task);

  if (id < 0) {
    kfree(task->stack);
    kfree(task);
    return -1;
  }

  return id;
}
