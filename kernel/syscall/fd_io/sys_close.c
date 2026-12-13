#include "../syscall.h"
#include <fs/vfs.h>

int sys_close(int fd) { return close(fd); }
