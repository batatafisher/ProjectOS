#include "../syscall.h"
#include <fs/vfs.h>

int sys_open(const char *path, int flags) { return open(path, flags); }
