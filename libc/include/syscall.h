#ifndef _SYSCALL_H
#define _SYSCALL_H

#include <stdint.h>

int syscall0(int number);
int syscall1(int number, uintptr_t arg1);
int syscall2(int number, uintptr_t arg1, uintptr_t arg2);
int syscall3(int number, uintptr_t arg1, uintptr_t arg2, uintptr_t arg3);
int syscall4(int number, uintptr_t arg1, uintptr_t arg2, uintptr_t arg3,
             uintptr_t arg4);
int syscall5(int number, uintptr_t arg1, uintptr_t arg2, uintptr_t arg3,
             uintptr_t arg4, uintptr_t arg5);

#endif
