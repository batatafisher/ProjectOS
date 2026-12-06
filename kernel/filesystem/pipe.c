#include "fs/vfs.h"
#include <fs/pipe.h>
#include <input/input.h>
#include <input/keyboard.h>
#include <kernel/asmutils.h>
#include <kernel/mmu.h>
#include <kernel/tty.h>
#include <stddef.h>
#include <stdint.h>
#include <task/scheduler.h>

static int pipe_read(vfs_file_t *fd, uint8_t *buffer, size_t size) {
  pipe_t *pipe = (pipe_t *)fd->priv;
  if (!pipe || !buffer)
    return -ERROR_BAD_FD;

  if (size == 0)
    return 0;

  int flags = irq_save();
  size_t bytes_read = 0;
  while (pipe->count == 0) {
    if (pipe->writers == 0) {
      irq_restore(flags);
      return 0; // EOF
    }
    wait(&pipe->readers_wait);
  }

  while (bytes_read < size && pipe->count > 0) {
    buffer[bytes_read++] = pipe->buffer[pipe->head];
    pipe->head = (pipe->head + 1) % PIPE_SIZE;
    pipe->count--;
  }
  wake_all(&pipe->writers_wait);
  irq_restore(flags);

  return bytes_read;
}

static int pipe_write(vfs_file_t *fd, const uint8_t *buffer, size_t size) {
  pipe_t *pipe = (pipe_t *)fd->priv;
  if (!pipe || !buffer)
    return -ERROR_BAD_FD;

  if (size == 0)
    return 0;

  int flags = irq_save();
  if (pipe->readers == 0) {
    irq_restore(flags);
    return -BROKEN_PIPE;
  }

  size_t bytes_written = 0;
  while (bytes_written < size) {
    while (pipe->count == PIPE_SIZE) {
      wait(&pipe->writers_wait);
      if (pipe->readers == 0) {
        irq_restore(flags);
        return -BROKEN_PIPE;
      }
    }

    while (bytes_written < size && pipe->count < PIPE_SIZE) {
      size_t tail = (pipe->head + pipe->count) % PIPE_SIZE;
      pipe->buffer[tail] = buffer[bytes_written++];
      pipe->count++;
    }

    if (bytes_written > 0)
      wake_all(&pipe->readers_wait);
  }

  irq_restore(flags);

  return bytes_written;
}

static int keyboard_read(vfs_file_t *fd, uint8_t *buffer, size_t size) {
  if (!fd || !buffer)
    return -ERROR_BAD_FD;
  if (size == 0)
    return 0;

  size_t bytes_read = 0;
  uint8_t c;
  uint32_t flags = irq_save();

  while (bytes_read < size) {
    if (!keyboard_dequeue(&c)) {
      wait(&kbd_wait_queue.readers_queue);
      continue;
    }

    if (c == '\b') {
      if (bytes_read > 0) {
        bytes_read--;
        terminal_write("\b", 1);
      }
      continue;
    }

    buffer[bytes_read++] = c;
    terminal_write((const char *)&c, 1);

    if (c == '\n')
      break;
  }

  irq_restore(flags);
  return bytes_read;
}

static int pipe_write_tty(vfs_file_t *fd, const uint8_t *buffer, size_t size) {
  if (!fd || (!buffer && size > 0))
    return -ERROR_BAD_FD;

  terminal_write(buffer, size);

  return size;
}

static int close_pipe_r(vfs_file_t *fd) {
  pipe_t *pipe = (pipe_t *)fd->priv;
  if (!pipe)
    return -ERROR_BAD_FD;
  uint32_t flag = irq_save();
  pipe->readers--;
  if (pipe->readers == 0)
    wake_all(&pipe->writers_wait);
  if (pipe->readers == 0 && pipe->writers == 0) {
    kfree(pipe->buffer);
    kfree(pipe);
  }
  irq_restore(flag);

  return 0;
}

static int close_pipe_w(vfs_file_t *fd) {
  pipe_t *pipe = (pipe_t *)fd->priv;
  if (!pipe)
    return -ERROR_BAD_FD;
  uint32_t flag = irq_save();
  pipe->writers--;
  if (pipe->writers == 0)
    wake_all(&pipe->readers_wait);
  if (pipe->readers == 0 && pipe->writers == 0) {
    kfree(pipe->buffer);
    kfree(pipe);
  }
  irq_restore(flag);

  return 0;
}

static int keyboard_close(vfs_file_t *fd) { return 0; }

static int tty_close(vfs_file_t *fd) { return 0; }

file_ops_t rd_ops = {
    .read = pipe_read,
    .write = NULL,
    .close = close_pipe_r,
};

file_ops_t wr_ops = {
    .read = NULL,
    .write = pipe_write,
    .close = close_pipe_w,
};

file_ops_t keyboard_ops = {
    .read = keyboard_read,
    .write = NULL,
    .close = keyboard_close,
};

file_ops_t tty_ops = {
    .read = NULL,
    .write = pipe_write_tty,
    .close = tty_close,
};

pipe_t *pipe_create() {
  pipe_t *pipe = kcalloc(1, sizeof(pipe_t));
  if (!pipe)
    return NULL;

  pipe->buffer = kcalloc(PIPE_SIZE, sizeof(uint8_t));
  if (!pipe->buffer) {
    kfree(pipe);
    return NULL;
  }
  return pipe;
}

int pipe_connect_r(vfs_file_t *read_end, pipe_t *pipe) {
  if (!read_end || !pipe)
    return -ERROR_BAD_FD;

  read_end->ops = &rd_ops;
  read_end->priv = pipe;
  read_end->refcount = 1;
  read_end->is_static = false;
  pipe->readers++;

  return 0;
}

int pipe_connect_w(vfs_file_t *write_end, pipe_t *pipe) {
  if (!write_end || !pipe)
    return -ERROR_BAD_FD;

  write_end->ops = &wr_ops;
  write_end->priv = pipe;
  write_end->refcount = 1;
  write_end->is_static = false;
  pipe->writers++;

  return 0;
}

int pipe_connect(vfs_file_t *read_end, vfs_file_t *write_end) {
  if (!read_end || !write_end)
    return -ERROR_BAD_FD;

  pipe_t *pipe = pipe_create();
  if (!pipe)
    return -ERROR_OUT_OF_MEMORY;

  if (pipe_connect_r(read_end, pipe) < 0)
    return -ERROR_BAD_FD;
  if (pipe_connect_w(write_end, pipe) < 0)
    return -ERROR_BAD_FD;

  return 0;
}

vfs_file_t *console_file(int fd) {
  static vfs_file_t stdin_file = {
      .ops = &keyboard_ops, .priv = NULL, .refcount = 1, .is_static = true};

  static vfs_file_t stdout_file = {
      .ops = &tty_ops, .priv = NULL, .refcount = 1, .is_static = true};

  static vfs_file_t stderr_file = {
      .ops = &tty_ops, .priv = NULL, .refcount = 1, .is_static = true};

  switch (fd) {
  case STDIN:
    return &stdin_file;
  case STDOUT:
    return &stdout_file;
  case STDERR:
    return &stderr_file;
  default:
    return NULL;
  }
}

void pipe(vfs_file_t *fds) {
  if (!fds)
    return; // TODO: future me please finish this
}
