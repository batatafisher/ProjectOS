#ifndef SYSCALL_H
#define SYSCALL_H

#include <arch/i386/arch.h>
#include <arch/i386/registers.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

// file decriptor I/O
int sys_read(int fd, uint8_t *buffer, size_t size);
int sys_write(int fd, const uint8_t *data, size_t size);
int sys_close(int fd);
int sys_lseek(int fd, uint32_t offset_hi, uint32_t offset_lo, int whence,
              off_t *result);
int sys_exec(int fd, registers_t *trap_frame);

// file system stuff
int sys_open(const char *path, int flags);

// proccesses/tasks
void sys_exit(int status);

#endif
