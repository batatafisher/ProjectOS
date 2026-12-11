#include <unistd.h>

int _start() {
  int buf[10];
  int count = read(STDIN_FILENO, buf, 10);
  write(STDOUT_FILENO, buf, count);
  return count;
}
