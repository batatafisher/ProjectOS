#ifndef _STDIO_H
#define _STDIO_H 1

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/cdefs.h>

#include <fs/vfs.h> // TODO: after userspace consider using syscalls instead

#define EOF (-1)

#ifdef __cplusplus
extern "C" {
#endif

#define stdin 0
#define stdout 1
#define stderr 2

int printf(const char *__restrict, ...);
int vprintf(const char *restrict format, va_list parameters);
int putchar(int);
int puts(const char *);
char getchar();
char *fgets(char *str, int n, int fd);

#ifdef __cplusplus
}
#endif

#endif
