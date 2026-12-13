#include <stdint.h>
#include <syscall.h>

inline int syscall3(int number, uintptr_t arg1, uintptr_t arg2,
                    uintptr_t arg3) {
  int result;

  asm volatile("int $0x80"
               : "=a"(result)
               : "a"(number), "b"(arg1), "c"(arg2), "d"(arg3)
               : "memory");

  return result;
}
