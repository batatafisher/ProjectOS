#include <stdint.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <syscall.h>
#include <unistd.h>

off_t lseek(int fd, off_t offset, int whence) {
  off_t result;
  uint32_t offset_lo = (uint32_t)offset;
  uint32_t offset_hi = (uint32_t)((uint64_t)offset >> 32);
  int ret =
      syscall5(SYS_LSEEK, fd, offset_hi, offset_lo, whence, (uintptr_t)&result);
  if (ret < 0)
    return ret; // TODO: later add errno and set it to the value of ret while
                // only returning -1
  return result;
}
