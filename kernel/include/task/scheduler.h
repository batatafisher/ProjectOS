#ifndef _TASK_SCHEDULER_H
#define _TASK_SCHEDULER_H

#include <task/task.h>

void schedule(void);
void init_scheduler(task_t *boot);
void wait(wait_queue_t *q);
void wake_all(wait_queue_t *q);
void wait_task(int tid);
extern void context_switch(uint32_t **prev_esp, uint32_t *new_esp);

#endif
