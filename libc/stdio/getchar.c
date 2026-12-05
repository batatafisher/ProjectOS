#include <stdio.h>

#if defined(__is_libk)
#include <kernel/tty.h>
#include <task/process.h>
#endif

int getchar() {
#if defined(__is_libk)
  uint8_t c;
  if (current_proc && current_proc->fds[stdin]) {
    if (read(stdin, &c, 1) == 1)
      return (int)c;
    return 0;
  } else {
    return EOF;
  }
#else
  // TODO: Implement stdio and the write system call.
  return EOF;
#endif
}
