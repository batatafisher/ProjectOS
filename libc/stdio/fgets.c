#include <stdio.h>

#if defined(__is_libk)
#include <fs/vfs.h>
#else
#include <unistd.h>
#endif

char *fgets(char *str, int n, int fd) {
  if (!str || n <= 0)
    return NULL;

  int r = read(fd, str, n - 1);

  if (r <= 0)
    return NULL;

  str[r] = '\0';
  return str;
}
