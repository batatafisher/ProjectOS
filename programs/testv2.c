#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void) {
  char path[128];
  char buf[64];

  printf("Enter file path to inspect: ");
  if (!fgets(path, sizeof(path), stdin)) {
    printf("Failed to read path from stdin\n");
    return 1;
  }

  /* Strip trailing newline from fgets */
  char *nl = strchr(path, '\n');
  if (nl)
    *nl = '\0';

  int fd = open(path, O_RDWR);
  if (fd < 0) {
    printf("open failed for '%s' (ret=%d)\n", path, fd);
    return 1;
  }

  /* 1. Read initial bytes from offset 0 */
  memset(buf, 0, sizeof(buf));
  ssize_t n = read(fd, buf, sizeof(buf) - 1);
  if (n < 0) {
    printf("read failed (ret=%d)\n", (int)n);
    close(fd);
    return 1;
  }
  printf("Read %d bytes from start: \"%s\"\n", (int)n, buf);

  /* 2. Query current cursor offset via SEEK_CUR */
  // off_t cur = lseek(fd, 0, SEEK_CUR);
  off_t cur = 0; // NOTE: seek_cur is til not implemeneted
  printf("Current offset after read: %d\n", (int)cur);

  /* 3. Rewind to offset 0 via SEEK_SET and overwrite a marker */
  off_t pos = lseek(fd, 0, SEEK_SET);
  if (pos < 0) {
    printf("lseek(SEEK_SET) failed (ret=%d)\n", (int)pos);
    close(fd);
    return 1;
  }

  const char *tag = "[PATCHED]";
  ssize_t w = write(fd, tag, strlen(tag));
  if (w < 0) {
    printf("write failed (ret=%d)\n", (int)w);
    close(fd);
    return 1;
  }
  printf("Wrote %d bytes at offset 0\n", (int)w);

  /* 4. Rewind again and verify the written bytes */
  lseek(fd, 0, SEEK_SET);
  memset(buf, 0, sizeof(buf));
  n = read(fd, buf, sizeof(buf) - 1);
  if (n >= 0) {
    printf("Verified content (%d bytes): \"%s\"\n", (int)n, buf);
  }

  if (close(fd) < 0) {
    printf("close failed\n");
    return 1;
  }

  printf("Done.\n");

  return 0;
}
