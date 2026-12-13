#ifndef _UNISTD_H
#define _UNISTD_H

#include <stddef.h>
#include <stdio.h>
#include <sys/types.h>

#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

ssize_t close(int fd);
ssize_t read(int fd, void *buffer, size_t count);
ssize_t write(int fd, const void *data, size_t count);
off_t lseek(int fd, off_t offset, int whence);

#endif
