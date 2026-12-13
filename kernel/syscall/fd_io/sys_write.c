#include "../syscall.h"
#include <fs/vfs.h>

int sys_write(int fd, const uint8_t *data, size_t size) {
  return write(fd, data, size);
}
