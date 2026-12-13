#include "../syscall.h"
#include "task/process.h"
#include <fs/vfs.h>
#include <stdint.h>

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

int sys_lseek(int fd, uint32_t offset_hi, uint32_t offset_lo, int whence,
              off_t *result) {
  if (!result)
    return -2; // error

  off_t offset = (uint64_t)offset_hi << 32 | (uint64_t)offset_lo;
  int ret;
  switch (whence) {
  case SEEK_SET:
    ret = seek(fd, offset);
    break;
  case SEEK_CUR:
    if (!current_proc || !current_proc->fds[fd])
      return -2;
    off_t current_offset = 0; // TODO: gets the current file offset, add it
                              // after fixing the vfs/ext2 relationship
    ret = seek(fd, current_offset + offset);
    break;
  case SEEK_END:
    if (!current_proc || !current_proc->fds[fd])
      return -3;
    // size_t file_size = 0;              // TODO: same as top
    // ret = seek(fd, file_size + offset);
    // break;
    return -4; // unsuported
  default:
    return -5;
  }
  if (ret < 0)
    return ret;
  *result = ret;
  return 0;
}
