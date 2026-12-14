#ifndef _FS_PIPE_H
#define _FS_PIPE_H

#include "task/scheduler.h"
#include <fs/vfs.h>
#include <stddef.h>
#include <stdint.h>

#define STDIN 0
#define STDOUT 1
#define STDERR 2

#define PIPE_SIZE 4096

typedef struct pipe {
  uint8_t *buffer;
  size_t head;
  size_t count;
  int readers;
  int writers;

  wait_queue_t readers_wait;
  wait_queue_t writers_wait;

} pipe_t;

vfs_file_t *console_file(int fd);
int pipe_connect(vfs_file_t *read_end, vfs_file_t *write_end);

#endif
