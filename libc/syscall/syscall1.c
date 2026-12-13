#include <stdint.h>
#include <syscall.h>

inline int syscall1(int number, uintptr_t arg1) {
  int result;

  asm volatile("int $0x80" : "=a"(result) : "a"(number), "b"(arg1) : "memory");

  return result;
}
