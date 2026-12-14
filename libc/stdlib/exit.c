#include <stdlib.h>
#include <sys/syscall.h>
#include <syscall.h>

__attribute__((__noreturn__)) void exit(int status) {
  syscall1(SYS_EXIT, status);
  abort();
}
