#include <stdint.h>
#include <stdio.h>
#if defined(__is_libk)
#include <fs/vfs.h>
#include <kernel/tty.h>
#include <task/process.h>
#else
#include <unistd.h>
#endif

int getchar() {
  uint8_t c;
#if defined(__is_libk)
  if (current_proc && current_proc->fds[stdin]) {
    if (read(stdin, &c, 1) == 1)
      return (int)c;
    return 0;
  } else {
    return EOF;
  }
#else
  if (read(stdin, &c, 1) == 1)
    return (int)c;
  return EOF;

// TODO: Implement stdio and the write system call.
#endif
}
