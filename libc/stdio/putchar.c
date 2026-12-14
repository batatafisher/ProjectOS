#include <stdint.h>
#include <stdio.h>
#if defined(__is_libk)
#include <kernel/tty.h>
#include <task/process.h>
#else
#include <unistd.h>
#endif

int putchar(int ic) {
#if defined(__is_libk)
  char c = (char)ic;
  if (current_proc && current_proc->fds[stdout]) {
    write(stdout, (const uint8_t *)&c, 1);
  } else {
    terminal_write(&c, sizeof(c));
  }
#else
  char c = (char)ic;
  write(stdout, (const uint8_t *)&c, 1);

#endif
  return ic;
}
