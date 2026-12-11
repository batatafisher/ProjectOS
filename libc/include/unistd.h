#ifndef _UNISTD_H
#define _UNISTD_H

#include <stddef.h>

#define STDIN_FILENO 0
#define STDOUT_FILENO 1
#define STDERR_FILENO 2

size_t read(int fd, void *buffer, size_t count);
size_t write(int fd, const void *data, size_t count);

#endif
