#include <syscall.h>

inline int syscall0(int number) {
  int result;

  asm volatile("int $0x80" : "=a"(result) : "a"(number) : "memory");

  return result;
}
