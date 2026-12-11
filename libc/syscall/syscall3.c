#include <syscall.h>

inline int syscall3(int number, int arg1, int arg2, int arg3) {
  int result;

  asm volatile("int $0x80"
               : "=a"(result)
               : "a"(number), "b"(arg1), "c"(arg2), "d"(arg3)
               : "memory");

  return result;
}
