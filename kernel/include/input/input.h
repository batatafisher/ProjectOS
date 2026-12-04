#ifndef _INPUT_INPUT_H
#define _INPUT_INPUT_H

#include <task/task.h>

typedef struct kbd_queue {
  wait_queue_t readers_queue;
} kbd_queue_t;

extern kbd_queue_t kbd_wait_queue;

#endif
