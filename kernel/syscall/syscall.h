#ifndef SYSCALL_H
#define SYSCALL_H

#include <stddef.h>
#include <stdint.h>

int sys_read(int fd, uint8_t *buffer, size_t size);
int sys_write(int fd, const uint8_t *data, size_t size);

#endif
