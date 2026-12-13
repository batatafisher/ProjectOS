#include <fcntl.h>
#include <stdint.h>
#include <sys/syscall.h>
#include <syscall.h>

int open(const char *path, int flags) {
  return syscall2(SYS_OPEN, (uintptr_t)path, flags);
}
