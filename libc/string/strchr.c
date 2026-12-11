#include <string.h>

char *strchr(const char *s, int c) {
  size_t i = 0;
  do {
    if (s[i] == (char)c)
      return (char *)s + i;
  } while (s[i++] != '\0');
  return NULL;
}
