#include "../syscall.h"
#include <fs/vfs.h>

int sys_read(int fd, uint8_t *buffer, size_t size) {
  return read(fd, buffer, size);
}
