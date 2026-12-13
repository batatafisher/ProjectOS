#include <sys/syscall.h>
#include <syscall.h>
#include <unistd.h>

ssize_t read(int fd, void *buffer, size_t count) {
  return syscall3(SYS_READ, fd, (int)buffer, count);
}
