#include <stdint.h>
#include <syscall.h>

inline int syscall2(int number, uintptr_t arg1, uintptr_t arg2) {
  int result;

  asm volatile("int $0x80"
               : "=a"(result)
               : "a"(number), "b"(arg1), "c"(arg2)
               : "memory");

  return result;
}
