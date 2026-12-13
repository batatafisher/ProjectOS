#ifndef _FCNTL_H
#define _FCNTL_H

#define O_CREATE (1 << 0)
#define O_TRUNC (1 << 1)
#define O_WRONLY (1 << 2)
#define O_RDONLY (1 << 3)
#define O_RDWR (O_RDONLY | O_WRONLY)

int open(const char *path, int flags);

#endif
