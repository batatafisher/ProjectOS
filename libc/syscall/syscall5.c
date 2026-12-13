#include <stdint.h>
#include <syscall.h>

inline int syscall5(int number, uintptr_t arg1, uintptr_t arg2, uintptr_t arg3,
                    uintptr_t arg4, uintptr_t arg5) {
  int result;

  asm volatile("int $0x80"
               : "=a"(result)
               : "a"(number), "b"(arg1), "c"(arg2), "d"(arg3), "S"(arg4),
                 "D"(arg5)
               : "memory");

  return result;
}
