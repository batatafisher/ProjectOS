#include "../commands.h"
#include <fs/vfs.h>
#include <kernel/shell.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

void cat(char *args[], int argc) {
  if (argc == 1) {
    char *path = args[0];
    int bytes_count;

    uint8_t buffer[1024];
    char *full_path = get_full_path(path);
    if (strcmp(full_path, "err") == 0) {
      printf("ERROR: path name too long\n");
      return;
    }
    int fd = open(full_path, O_RDONLY);
    if (fd >= 0) {
      while ((bytes_count = read(fd, buffer, sizeof(buffer) - 1)) > 0) {
        buffer[bytes_count] = '\0';
        printf("%s", (char *)buffer);
      }

      if (bytes_count < 0) {
        printf("ERROR: couldnt read file");
      }
      printf("\n");
      close(fd);
      return;
    } else {
      printf("ERROR: invalid path\n");
      return;
    }
  }
  printf("USAGE: cat [path]\n");
  return;
}
