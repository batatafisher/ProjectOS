#include "commands.h"
#include <stdio.h>

void test(char *args[], int argc) {
  char buffer[123];
  fgets(buffer, 123, stdin);
  printf("%s", buffer);
  return;
}
