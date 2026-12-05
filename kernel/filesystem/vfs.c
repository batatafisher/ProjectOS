#include <fs/ext2.h>
#include <fs/vfs.h>
#include <kernel/mmu.h>
#include <stddef.h>
#include <stdint.h>
#include <task/task.h>

// === a struct of functions for future compatibility with other filesystems ===
typedef struct {
  int (*create)(const char *path);
  int (*mkdir)(const char *path);
  int (*open)(const char *path, uint32_t flags);
  int (*read)(int fd, uint8_t *buffer, size_t size);
  int (*write)(int fd, const uint8_t *data, size_t size);
  int (*list)(const char *path, dir_info_t *out_entries, int max_entries);
  int (*unlink)(const char *path);
  int (*rmdir)(const char *path);
  int (*close)(int fd);
  int (*stat)(const char *path);
  int (*truncate)(const char *path, size_t length);
  int (*ftruncate)(int fd, size_t length);

  int (*init_fs)();
} vfs_driver_t;

vfs_driver_t ext2 = {.create = create_ext2,
                     .mkdir = mkdir_ext2,
                     .open = open_ext2,
                     .read = read_ext2,
                     .write = write_ext2,
                     .list = list_dir_ext2,
                     .unlink = unlink_ext2,
                     .close = close_ext2,
                     .stat = stat_ext2,
                     .init_fs = init_ext2,
                     .rmdir = remove_dir_ext2,
                     .truncate = truncate_ext2,
                     .ftruncate = ftruncate_ext2};

vfs_driver_t *active_fs = &ext2;

static int fs_read(vfs_file_t *fd, uint8_t *buffer, size_t size) {
  if (!active_fs || !active_fs->read)
    return -ERROR_FILESYSTEM;
  return active_fs->read((int)(intptr_t)fd->priv, buffer, size);
}

static int fs_write(vfs_file_t *fd, const uint8_t *buffer, size_t size) {
  if (!active_fs || !active_fs->write)
    return -ERROR_FILESYSTEM;
  return active_fs->write((int)(intptr_t)fd->priv, buffer, size);
}

static int fs_close(vfs_file_t *fd) {
  if (!active_fs || !active_fs->close)
    return -ERROR_FILESYSTEM;
  return active_fs->close((int)(intptr_t)fd->priv);
}

static const file_ops_t fs_file_ops = {fs_read, fs_write, fs_close};

int fd_install(vfs_file_t *file) {
  for (int i = 3; i < MAX_FILES; i++) {
    if (!current_proc->fds[i]) {
      current_proc->fds[i] = file;
      return i;
    }
  }
  return -ERROR_FILESYSTEM;
}

vfs_file_t *fd_get(int fd) {
  if (fd < 0 || fd >= MAX_FILES)
    return NULL;
  return current_proc->fds[fd];
}

int state(const char *path) {
  if (!active_fs || !active_fs->stat)
    return -ERROR_FILESYSTEM;

  return active_fs->stat(path);
}

int init_fs() {
  if (!active_fs || !active_fs->init_fs)
    return -ERROR_FILESYSTEM;

  return active_fs->init_fs();
}

int create(const char *path) {
  if (!active_fs || !active_fs->create)
    return -ERROR_FILESYSTEM;

  return active_fs->create(path);
}

int mkdir(const char *path) {
  if (!active_fs || !active_fs->mkdir)
    return -ERROR_FILESYSTEM;

  return active_fs->mkdir(path);
}

int truncate(const char *path, size_t length) {
  if (!active_fs || !active_fs->truncate)
    return -ERROR_FILESYSTEM;

  return active_fs->truncate(path, length);
}

int ftruncate(int fd, size_t length) {
  if (!active_fs || !active_fs->ftruncate)
    return -ERROR_FILESYSTEM;

  return active_fs->ftruncate(fd, length);
}

int open(const char *path, uint32_t flags) {
  if (!active_fs || !active_fs->open)
    return -ERROR_FILESYSTEM;

  int fd = active_fs->open(path, flags);
  if (fd < 0)
    return fd;
  struct vfs_file *file = (vfs_file_t *)kmalloc(sizeof(vfs_file_t));
  if (!file) {

    active_fs->close(fd); // Close the underlying filesystem fd to avoid leaks
    return -ERROR_OUT_OF_MEMORY;
  }
  file->ops = (file_ops_t *)&fs_file_ops;
  file->priv = (void *)(intptr_t)
      fd; // store the underlying filesystem fd as the pointer address
  file->refcount = 1;
  file->is_static = false;
  int proc_fd = fd_install(file);
  if (proc_fd < 0) {
    kfree(file);
    active_fs->close(fd); // Close the underlying filesystem fd to avoid leaks
    return proc_fd;
  }
  return proc_fd;
}

int read(int fd, uint8_t *buffer, size_t size) {
  vfs_file_t *file = fd_get(fd);
  if (!file || !file->ops || !file->ops->read)
    return -ERROR_BAD_FD;
  return file->ops->read(file, buffer, size);
}

int write(int fd, const uint8_t *data, size_t size) {
  vfs_file_t *file = fd_get(fd);
  if (!file || !file->ops || !file->ops->write)
    return -ERROR_BAD_FD;
  return file->ops->write(file, data, size);
}

int list(const char *path, dir_info_t *out_entries, int max_entries) {
  if (!active_fs || !active_fs->list)
    return -ERROR_FILESYSTEM;

  return active_fs->list(path, out_entries, max_entries);
}

int unlink(const char *path) {
  if (!active_fs || !active_fs->unlink)
    return -ERROR_FILESYSTEM;

  return active_fs->unlink(path);
}

int rmdir(const char *path) {
  if (!active_fs || !active_fs->rmdir)
    return -ERROR_FILESYSTEM;

  return active_fs->rmdir(path);
}

int close(int fd) { // drop the slot, then the reference
  vfs_file_t *f = fd_get(fd);
  if (!f)
    return -ERROR_BAD_FD;
  current_proc->fds[fd] = NULL;
  if (f->is_static)
    return 0;
  if (--f->refcount > 0)
    return 0;
  int r = f->ops->close(f);
  kfree(f);
  return r;
}
