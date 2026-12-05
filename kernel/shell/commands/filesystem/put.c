#include "../commands.h"
#include <fs/vfs.h>
#include <kernel/shell.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

void put(char *args[], int argc) {
  if (argc > 1) {
    char *path = args[0];
    int bytes_written;
    size_t size = 0;
    for (int i = 0; i < argc; i++)
      size += strlen(args[i]) + 1;

    char *buffer = kcalloc(1, sizeof(char) * size);
    if (buffer == NULL) {
      printf("ERROR: out of memory\n");
      return;
    }
    for (int i = 1; i < argc; i++) {
      strcat(buffer, args[i]);
      strcat(buffer, " ");
    }
    char *full_path = get_full_path(path);
    if (strcmp(full_path, "err") == 0) {
      kfree(buffer);
      printf("ERROR: path name too long\n");
      return;
    }
    int fd = open(full_path, O_WRONLY | O_TRUNC);
    if (fd >= 0) {
      bytes_written = write(fd, (uint8_t *)buffer, strlen(buffer));
      close(fd);
      kfree(buffer);
      if (bytes_written < 0) {
        printf("ERROR: couldnt write to file\n");
        return;
      }
      printf("ok\n");
      return;
    } else {
      kfree(buffer);
      printf("ERROR: invalid path\n");
      return;
    }
  }
  printf("USAGE: put [path] [text]\n");
  return;
}
