#ifndef _FS_VFS_H
#define _FS_VFS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define NO_ERROR 0
#define ERROR_DIR_NOT_FOUND 1
#define ERROR_FILE_NOT_FOUND 2
#define ERROR_NO_PATH_PROVIDED 3
#define ERROR_FILESYSTEM 4
#define ERROR_NO_SPACE 5
#define ERROR_INVALID_PATH 6
#define ERROR_FILE_TOO_BIG 7
#define ERROR_EXPECTED_FILE_FOUND_DIR 8
#define WARNING_NO_SPCAE_IN_FILE 9
#define UNEXPECTED_ERROR 10
#define ERROR_DIR_ALREADY_EXIST 11
#define ERROR_FILE_ALREADY_EXIST 12
#define ERROR_FORBIDDEN 13
#define ERROR_DIR_NOT_EMPTY 14
#define ERROR_NOT_A_DIR 15
#define ERROR_FILENAME_TOO_BIG 16
#define ERROR_PATH_EXEEDED_MAX_DEPTH 17
#define ERROR_OUT_OF_MEMORY 18
#define ERROR_STORAGE_DRIVER 19
#define ERROR_BAD_FD 20
#define BROKEN_PIPE 21
#define ERROR_IDK 22
#define ERROR_TEST 23

#define O_CREATE (1 << 0)
#define O_TRUNC (1 << 1)
#define O_WRONLY (1 << 2)
#define O_RDONLY (1 << 3)
#define O_RDWR (O_RDONLY | O_WRONLY)

typedef struct {
  uint32_t inode;
  uint8_t file_type;
  char name[256];
} dir_info_t;

typedef struct vfs_file vfs_file_t;

typedef struct {
  int (*read)(vfs_file_t *fd, uint8_t *buffer, size_t size);
  int (*write)(vfs_file_t *fd, const uint8_t *buffer, size_t size);
  int (*close)(vfs_file_t *fd);
} file_ops_t;

typedef struct vfs_file {
  file_ops_t *ops;
  void *priv; // pipe_t * or an int fd for the underlying filesystem
  int refcount;
  bool is_static;
} vfs_file_t;

int init_fs();
int create(const char *path);
int mkdir(const char *path);
int open(const char *path, uint32_t flags);
int read(int fd, uint8_t *buffer, size_t size);
int write(int fd, const uint8_t *data, size_t size);
int list(const char *path, dir_info_t *out_entries, int max_entries);
int unlink(const char *path);
int rmdir(const char *path);
int close(int fd);
int state(const char *path);
int truncate(const char *path, size_t length);
off_t seek(int fd, off_t offset);

int fd_install(vfs_file_t *file); // for testing

#endif
