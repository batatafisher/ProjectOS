#include "sys/types.h"
#include <fs/ext2.h>
#include <fs/vfs.h>
#include <kernel/asmutils.h>
#include <kernel/mmu.h>
#include <kernel/panic.h>
#include <stddef.h>
#include <stdint.h>
#include <task/process.h>
#include <task/scheduler.h>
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
  off_t (*seek)(int fd, off_t offset);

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
                     .ftruncate = ftruncate_ext2,
                     .seek = seek_ext2};

vfs_driver_t *active_fs = &ext2;

static task_t *fs_owner = NULL;
static int depth = 0;
static wait_queue_t fs_wait = {0};

static void fs_lock(void) {
  uint32_t flags = irq_save();
  while (fs_owner != NULL && fs_owner != current_task)
    wait(&fs_wait);
  fs_owner = current_task;
  depth++;
  irq_restore(flags);
}

static void fs_unlock(void) {
  uint32_t flags = irq_save();

  if (fs_owner != current_task || depth <= 0) {
    irq_restore(flags);
    kerror("filesystem mutex ownership violation");
  }

  if (--depth == 0) {
    fs_owner = NULL;
    wake_all(&fs_wait);
  }

  irq_restore(flags);
}

static int fs_read(vfs_file_t *fd, uint8_t *buffer, size_t size) {
  fs_lock();
  if (!active_fs || !active_fs->read) {
    fs_unlock();
    return -ERROR_FILESYSTEM;
  }

  int r = active_fs->read((int)(intptr_t)fd->priv, buffer, size);
  fs_unlock();
  return r;
}

static int fs_write(vfs_file_t *fd, const uint8_t *buffer, size_t size) {

  fs_lock();
  if (!active_fs || !active_fs->write) {
    fs_unlock();
    return -ERROR_FILESYSTEM;
  }

  int r = active_fs->write((int)(intptr_t)fd->priv, buffer, size);
  fs_unlock();
  return r;
}

static int fs_close(vfs_file_t *fd) {

  fs_lock();
  if (!active_fs || !active_fs->close) {
    fs_unlock();
    return -ERROR_FILESYSTEM;
  }

  int r = active_fs->close((int)(intptr_t)fd->priv);
  fs_unlock();
  return r;
}

static const file_ops_t fs_file_ops = {fs_read, fs_write, fs_close};

int fd_install(vfs_file_t *file) {
  int flags = irq_save();
  for (int i = 3; i < MAX_FILES; i++) {
    if (!current_proc->fds[i]) {
      current_proc->fds[i] = file;
      irq_restore(flags);
      return i;
    }
  }
  irq_restore(flags);
  return -ERROR_FILESYSTEM;
}

vfs_file_t *fd_get(int fd) {
  if (fd < 0 || fd >= MAX_FILES)
    return NULL;
  return current_proc->fds[fd];
}

vfs_file_t *file_get(int fd) {
  int flags = irq_save();
  vfs_file_t *file = fd_get(fd);
  if (!file) {
    irq_restore(flags);
    return NULL;
  }
  file->refcount++;
  irq_restore(flags);
  return file;
}

int file_put(vfs_file_t *file) {
  if (!file)
    return -ERROR_BAD_FD;

  int flags = irq_save();
  int err = NO_ERROR;

  if (file->refcount <= 0) {
    irq_restore(flags);
    kerror("filesystem reference count curruption");
  }

  bool destroy = --file->refcount == 0;

  irq_restore(flags);

  if (destroy) {
    if (file->ops && file->ops->close)
      err = file->ops->close(file);

    kfree(file);
  }
  return err;
}

int state(const char *path) {

  fs_lock();
  if (!active_fs || !active_fs->stat) {
    fs_unlock();
    return -ERROR_FILESYSTEM;
  }

  int r = active_fs->stat(path);
  fs_unlock();
  return r;
}

int init_fs() {
  if (!active_fs || !active_fs->init_fs)
    return -ERROR_FILESYSTEM;

  return active_fs->init_fs();
}

int create(const char *path) {

  fs_lock();
  if (!active_fs || !active_fs->create) {
    fs_unlock();
    return -ERROR_FILESYSTEM;
  }

  int r = active_fs->create(path);
  fs_unlock();
  return r;
}

int mkdir(const char *path) {

  fs_lock();
  if (!active_fs || !active_fs->mkdir) {
    fs_unlock();
    return -ERROR_FILESYSTEM;
  }

  int r = active_fs->mkdir(path);
  fs_unlock();
  return r;
}

int truncate(const char *path, size_t length) {

  fs_lock();
  if (!active_fs || !active_fs->truncate) {
    fs_unlock();
    return -ERROR_FILESYSTEM;
  }

  int r = active_fs->truncate(path, length);
  fs_unlock();
  return r;
}

int ftruncate(int fd, size_t length) {
  vfs_file_t *file = file_get(fd);

  if (!file)
    return -ERROR_BAD_FD;

  if (file->ops != &fs_file_ops) {
    file_put(file);
    return -ERROR_BAD_FD;
  }

  fs_lock();

  int r = -ERROR_FILESYSTEM;

  if (active_fs && active_fs->ftruncate)
    r = active_fs->ftruncate((int)(intptr_t)file->priv, length);

  fs_unlock();

  file_put(file);
  return r;
}

off_t seek(int fd, off_t offset) {
  vfs_file_t *file = file_get(fd);

  if (!file)
    return -ERROR_BAD_FD;

  if (file->ops != &fs_file_ops) {
    file_put(file);
    return -ERROR_BAD_FD;
  }

  fs_lock();

  int r = -ERROR_FILESYSTEM;

  if (active_fs && active_fs->seek)
    r = active_fs->seek((int)(intptr_t)file->priv, offset);

  fs_unlock();

  file_put(file);
  return r;
}

int open(const char *path, uint32_t flags) {

  fs_lock();
  if (!active_fs || !active_fs->open) {
    fs_unlock();
    return -ERROR_FILESYSTEM;
  }

  int fd = active_fs->open(path, flags);
  fs_unlock();
  if (fd < 0)
    return fd;
  struct vfs_file *file = (vfs_file_t *)kmalloc(sizeof(vfs_file_t));
  if (!file) {

    fs_lock();
    active_fs->close(fd); // Close the underlying filesystem fd to avoid leaks
    fs_unlock();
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
    fs_lock();
    active_fs->close(fd); // Close the underlying filesystem fd to avoid leaks
    fs_unlock();
    return proc_fd;
  }
  return proc_fd;
}

int read(int fd, uint8_t *buffer, size_t size) {
  vfs_file_t *file = file_get(fd);

  if (!file)
    return -ERROR_BAD_FD;

  if (!file->ops || !file->ops->read) {
    file_put(file);
    return -ERROR_BAD_FD;
  }

  int ret = file->ops->read(file, buffer, size);

  file_put(file);
  return ret;
}

int write(int fd, const uint8_t *data, size_t size) {
  vfs_file_t *file = file_get(fd);

  if (!file)
    return -ERROR_BAD_FD;

  if (!file->ops || !file->ops->write) {
    file_put(file);
    return -ERROR_BAD_FD;
  }

  int ret = file->ops->write(file, data, size);

  file_put(file);
  return ret;
}

int list(const char *path, dir_info_t *out_entries, int max_entries) {

  fs_lock();
  if (!active_fs || !active_fs->list) {
    fs_unlock();
    return -ERROR_FILESYSTEM;
  }
  int r = active_fs->list(path, out_entries, max_entries);
  fs_unlock();
  return r;
}

int unlink(const char *path) {

  fs_lock();
  if (!active_fs || !active_fs->unlink) {
    fs_unlock();
    return -ERROR_FILESYSTEM;
  }

  int r = active_fs->unlink(path);
  fs_unlock();
  return r;
}

int rmdir(const char *path) {

  fs_lock();
  if (!active_fs || !active_fs->rmdir) {
    fs_unlock();
    return -ERROR_FILESYSTEM;
  }

  int r = active_fs->rmdir(path);
  fs_unlock();
  return r;
}

int close(int fd) {
  int flags = irq_save();

  vfs_file_t *file = fd_get(fd);

  if (!file) {
    irq_restore(flags);
    return -ERROR_BAD_FD;
  }

  current_proc->fds[fd] = NULL;
  if (file->is_static) {
    irq_restore(flags);
    return 0;
  }

  irq_restore(flags);

  return file_put(file);
}
