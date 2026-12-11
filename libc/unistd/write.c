#include <sys/syscall.h>
#include <syscall.h>
#include <unistd.h>

size_t write(int fd, const void *data, size_t count) {
  return syscall3(SYS_WRITE, fd, (int)data, count);
}
