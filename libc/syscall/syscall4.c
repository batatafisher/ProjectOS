#include <stdint.h>
#include <syscall.h>

inline int syscall4(int number, uintptr_t arg1, uintptr_t arg2, uintptr_t arg3,
                    uintptr_t arg4) {
  int result;

  asm volatile("int $0x80"
               : "=a"(result)
               : "a"(number), "b"(arg1), "c"(arg2), "d"(arg3), "S"(arg4)
               : "memory");

  return result;
}
