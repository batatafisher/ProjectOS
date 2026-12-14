#include "fs/vfs.h"
#include <drivers/ata.h>
#include <fs/ext2.h>
#include <kernel/klib.h>
#include <kernel/mmu.h>
#include <kernel/panic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK_SIZE 1024

static ext2_filesystem fs;

#define MAX_FILES 128
#define MAX_ICACHE 32
#define MAX_FILENAME 255
#define MAX_PATH_DEPTH 16

#define PARENT_PATH_MAX (MAX_FILENAME * MAX_PATH_DEPTH + 1)
#define PTRS_PER_BLOCK (BLOCK_SIZE / sizeof(uint32_t))

static ext2_icache_t icache[MAX_ICACHE];
static struct file open_files[MAX_FILES];

const driverdata_t qemu_disk = {
    .tf = 0x1f0, .dcr = 0x3f6, .sbits = 0xe0, .stLBA = 0, .prtlen = 131072};

const driverdata_t *disk = &qemu_disk;

bool read_block(const unsigned int block_num, uint16_t *block) {
  uint16_t *ptr = block;
  int32_t sectors = 2;
  uint32_t lba_num = block_num * 2;
  return read_ata_st(&sectors, &ptr, disk, &lba_num);
}

bool read_superblock(ext2_superblock *sb) {
  uint16_t block[BLOCK_SIZE / 2];
  if (!read_block(1, block))
    return false;
  memcpy(sb, block, sizeof(ext2_superblock));
  return true;
}

bool read_groupblock(int group_num, ext2_blockgroup *bg) {
  uint16_t block[BLOCK_SIZE / 2];
  uint32_t table_start = (BLOCK_SIZE == 1024) ? 2 : 1;
  uint32_t block_num =
      table_start + (group_num * sizeof(ext2_blockgroup)) / BLOCK_SIZE;
  uint32_t offset = (group_num * sizeof(ext2_blockgroup)) % BLOCK_SIZE;

  if (!read_block(block_num, block))
    return false;
  memcpy(bg, (uint8_t *)block + offset, sizeof(ext2_blockgroup));
  return true;
}

static bool read_disk_inode(int inode_num, ext2_inodes *inode) {
  uint16_t block[BLOCK_SIZE / 2];

  uint32_t group = (inode_num - 1) / fs.sb.s_inodes_per_group;
  ext2_blockgroup bg = fs.gdt[group];

  uint32_t index = (inode_num - 1) % fs.sb.s_inodes_per_group;
  uint32_t inode_table_block =
      bg.bg_inode_table + (index * fs.sb.s_inode_size) / BLOCK_SIZE;

  uint32_t inode_offset = (index * fs.sb.s_inode_size) % BLOCK_SIZE;

  if (!read_block(inode_table_block, block))
    return false;
  memcpy(inode, (uint8_t *)block + inode_offset, sizeof(ext2_inodes));
  return true;
}

bool write_block(const unsigned int block_num, uint16_t *block) {
  const uint16_t *ptr = block;
  int32_t sectors = 2;
  uint32_t lba_num = block_num * 2;
  return write_ata_st(&sectors, &ptr, disk, &lba_num);
}

static bool write_disk_inode(uint32_t inode_num, ext2_inodes *inode) {
  if (inode_num == 2)
    fs.root_inode = *inode;

  uint16_t block[BLOCK_SIZE / 2];

  uint32_t group = (inode_num - 1) / fs.sb.s_inodes_per_group;
  ext2_blockgroup bg = fs.gdt[group];

  uint32_t index = (inode_num - 1) % fs.sb.s_inodes_per_group;
  uint32_t inode_table_block =
      bg.bg_inode_table + (index * fs.sb.s_inode_size) / BLOCK_SIZE;
  uint32_t inode_offset = (index * fs.sb.s_inode_size) % BLOCK_SIZE;

  uint8_t inode_record[256];

  if (!read_block(inode_table_block, block))
    return false;

  uint8_t *disk_inode = (uint8_t *)block + inode_offset;

  memcpy(inode_record, disk_inode, fs.sb.s_inode_size);

  memcpy(inode_record, inode, sizeof(ext2_inodes));

  memcpy(disk_inode, inode_record, fs.sb.s_inode_size);

  return write_block(inode_table_block, block);
}

static ext2_icache_t *icache_find(uint32_t inode_num) {
  for (int i = 0; i < MAX_ICACHE; i++) {
    if (icache[i].valid && icache[i].inode_num == inode_num) {
      return &icache[i];
    }
  }
  return NULL;
}

static ext2_icache_t *icache_victim(void) {
  ext2_icache_t *least_used = NULL;
  for (int i = 0; i < MAX_ICACHE; i++) {
    if (!icache[i].valid)
      return &icache[i];
    if (!least_used && icache[i].ref == 0)
      least_used = &icache[i];
    if (least_used && least_used->usage > icache[i].usage && icache[i].ref == 0)
      least_used = &icache[i];
  }
  return least_used;
}

static void icache_put(uint32_t inode_num, ext2_inodes *inode) {
  ext2_icache_t *free_slot = icache_find(inode_num);

  if (!free_slot) {
    free_slot = icache_victim();
    if (!free_slot)
      return;
    free_slot->ref = 0;
    free_slot->usage = 0;
    free_slot->inode_num = inode_num;

    free_slot->unlinked = false;
  }

  free_slot->valid = true;
  free_slot->inode = *inode;
}

static void icache_invalidate(uint32_t inode_num) {
  ext2_icache_t *some_icache = icache_find(inode_num);
  if (some_icache) {
    some_icache->unlinked = false;
    some_icache->valid = false;
  }
}

bool read_inode(int num, ext2_inodes *out) {
  ext2_icache_t *c = icache_find(num);
  if (c) {
    c->usage++;
    *out = c->inode;
    return true;
  } // hit: no disk read

  if (!read_disk_inode(num, out))
    return false;

  icache_put(num, out); // miss: fill the cache
  return true;
}

ext2_icache_t *inode_get(uint32_t num) {
  ext2_icache_t *c = icache_find(num);

  if (!c) {
    ext2_inodes inode;

    if (!read_disk_inode(num, &inode))
      return NULL;

    icache_put(num, &inode);
    c = icache_find(num);

    if (!c)
      return NULL;
  }

  c->usage++;
  c->ref++;

  return c;
}

void inode_put(ext2_icache_t *inode_cache) {
  if (inode_cache && inode_cache->ref > 0)
    inode_cache->ref--;
}

bool inode_sync(ext2_icache_t *ic) {
  if (!ic || !ic->valid)
    return false;

  return write_disk_inode(ic->inode_num, &ic->inode);
}

bool write_inode(uint32_t num, ext2_inodes *in) {
  if (!write_disk_inode(num, in))
    return false;
  icache_put(num, in);
  return true;
}

bool flush_gdt(uint32_t group_num) {
  uint16_t block[BLOCK_SIZE / 2];
  uint32_t table_start = (BLOCK_SIZE == 1024) ? 2 : 1;
  uint32_t block_num =
      table_start + (group_num * sizeof(ext2_blockgroup)) / BLOCK_SIZE;
  uint32_t offset = (group_num * sizeof(ext2_blockgroup)) % BLOCK_SIZE;

  if (!read_block(block_num, block))
    return false;
  memcpy((uint8_t *)block + offset, &fs.gdt[group_num],
         sizeof(ext2_blockgroup));
  return write_block(block_num, block);
}

bool flush_superblock() {
  uint16_t block[BLOCK_SIZE / 2];
  if (!read_block(1, block))
    return false;
  memcpy(block, &fs.sb, sizeof(ext2_superblock));
  return write_block(1, block);
}

bool free_block(uint32_t block_num) {
  if (block_num == 0)
    return false;

  uint32_t relative_block = block_num - fs.sb.s_first_data_block;

  uint32_t group_num = relative_block / fs.sb.s_blocks_per_group;

  uint32_t index = relative_block % fs.sb.s_blocks_per_group;

  uint16_t bitmap_buf[BLOCK_SIZE / 2];

  if (!read_block(fs.gdt[group_num].bg_block_bitmap, bitmap_buf))
    return false;

  clear_bit(index, (uint8_t *)bitmap_buf);

  if (!write_block(fs.gdt[group_num].bg_block_bitmap, bitmap_buf))
    return false;

  fs.gdt[group_num].bg_free_blocks_count++;
  fs.sb.s_free_blocks_count++;

  if (!flush_gdt(group_num))
    return false;
  return flush_superblock();
}

bool free_inode(uint32_t inode_num) {
  if (inode_num == 0)
    return false;

  icache_invalidate(inode_num);

  uint32_t relative_inode = inode_num - 1;

  uint32_t group_num = relative_inode / fs.sb.s_inodes_per_group;

  uint32_t index = relative_inode % fs.sb.s_inodes_per_group;
  uint16_t bitmap_buf[BLOCK_SIZE / 2];
  if (!read_block(fs.gdt[group_num].bg_inode_bitmap, bitmap_buf))
    return false;

  if (!test_bit(index, (uint8_t *)bitmap_buf))
    return true;

  clear_bit(index, (uint8_t *)bitmap_buf);
  if (!write_block(fs.gdt[group_num].bg_inode_bitmap, bitmap_buf))
    return false;

  fs.gdt[group_num].bg_free_inodes_count++;
  fs.sb.s_free_inodes_count++;

  if (!flush_gdt(group_num))
    return false;
  return flush_superblock();
}

bool get_single_inderect(uint32_t *inderect_block, int index,
                         uint32_t *block_num_out) {
  if (!inderect_block || !block_num_out || index < 0 ||
      index >= (int)PTRS_PER_BLOCK)
    return false;
  *block_num_out = 0;

  *block_num_out = inderect_block[index];
  return true;
}

bool put_single_inderect(uint32_t *inderect_block, uint32_t inderect_block_num,
                         int index, uint32_t block_num) {
  if (inderect_block_num == 0 || index < 0 || index >= (int)PTRS_PER_BLOCK)
    return false;
  if (!inderect_block)
    return false;

  inderect_block[index] = block_num;
  if (!write_block(inderect_block_num, (uint16_t *)inderect_block))
    return false;

  return true;
}

int lookup_dir(const char *name, ext2_inodes *inode) {
  uint16_t block[BLOCK_SIZE / 2];
  int found = 0;
  for (int b = 0; b < 12; b++) {
    if (inode->i_block[b] == 0)
      break;
    if (!read_block(inode->i_block[b], block))
      return -ERROR_STORAGE_DRIVER;

    uint32_t offset = 0;

    while (offset < BLOCK_SIZE) {
      ext2_dir_entry *entry = (ext2_dir_entry *)((uint8_t *)block + offset);

      if (entry->inode != 0 && entry->name_len == strlen(name) &&
          memcmp(name, entry->name, entry->name_len) == 0) {

        if (!read_inode(entry->inode, inode))
          return -ERROR_STORAGE_DRIVER;

        found = 1;
        break;
      }
      if (entry->rec_len == 0)
        break;
      offset += entry->rec_len;
    }

    if (found)
      break;
  }
  if (!found)
    return -ERROR_DIR_NOT_FOUND;
  return NO_ERROR;
}

uint32_t allocate_block() {
  uint32_t num_groups = (fs.sb.s_blocks_count + fs.sb.s_blocks_per_group - 1) /
                        fs.sb.s_blocks_per_group;

  for (uint32_t g = 0; g < num_groups; g++) {
    ext2_blockgroup *bg = &fs.gdt[g];

    if (bg->bg_free_blocks_count == 0)
      continue;

    uint16_t bitmap_block[BLOCK_SIZE / 2];
    if (!read_block(bg->bg_block_bitmap, bitmap_block))
      return 0;
    uint8_t *bitmap = (uint8_t *)bitmap_block;

    for (uint32_t i = 0; i < fs.sb.s_blocks_per_group; i++) {
      if (!test_bit(i, bitmap)) {
        set_bit(i, bitmap);
        if (!write_block(bg->bg_block_bitmap, bitmap_block))
          return 0;

        bg->bg_free_blocks_count--;
        fs.sb.s_free_blocks_count--;

        if (!flush_gdt(g) || !flush_superblock())
          return 0;

        return (g * fs.sb.s_blocks_per_group) + i + fs.sb.s_first_data_block;
      }
    }
  }

  return 0;
}

uint32_t allocate_inode() {
  uint32_t num_groups = (fs.sb.s_inodes_count + fs.sb.s_inodes_per_group - 1) /
                        fs.sb.s_inodes_per_group;

  for (uint32_t g = 0; g < num_groups; g++) {
    ext2_blockgroup *bg = &fs.gdt[g];

    if (bg->bg_free_inodes_count == 0)
      continue;

    uint16_t bitmap_block[BLOCK_SIZE / 2];
    if (!read_block(bg->bg_inode_bitmap, bitmap_block))
      return 0;
    uint8_t *bitmap = (uint8_t *)bitmap_block;

    for (uint32_t i = 0; i < fs.sb.s_inodes_per_group; i++) {
      if (!test_bit(i, bitmap)) {
        set_bit(i, bitmap);
        if (!write_block(bg->bg_inode_bitmap, bitmap_block))
          return 0;

        bg->bg_free_inodes_count--;
        fs.sb.s_free_inodes_count--;

        if (!flush_gdt(g) || !flush_superblock())
          return 0;

        return (g * fs.sb.s_inodes_per_group) + i + 1;
      }
    }
  }

  return 0;
}

int make_dir_entry(const char *name, uint32_t new_inode, ext2_inodes *parent,
                   uint8_t file_type) {
  uint16_t block[BLOCK_SIZE / 2];

  uint16_t name_len = strlen(name);
  uint16_t needed = 8 + ((name_len + 3) & ~3);

  for (int b = 0; b < 12; b++) {

    if (parent->i_block[b] == 0) {
      uint32_t new_block_num = allocate_block();
      if (new_block_num == 0)
        break;
      parent->i_block[b] = new_block_num;
      parent->i_size += BLOCK_SIZE;
      parent->i_blocks += BLOCK_SIZE / 512;
      memset(block, 0, BLOCK_SIZE);
      ext2_dir_entry *entry = (ext2_dir_entry *)((uint8_t *)block);
      entry->rec_len = BLOCK_SIZE;
      entry->inode = new_inode;
      entry->name_len = name_len;
      entry->file_type = file_type;
      memcpy(entry->name, name, name_len);
      if (!write_block(new_block_num, block))
        return -ERROR_STORAGE_DRIVER;
      return -NO_ERROR;
    }

    if (parent->i_block[b] != 0) {

      if (!read_block(parent->i_block[b], block))
        return -ERROR_STORAGE_DRIVER;

      uint32_t offset = 0;

      while (offset < BLOCK_SIZE) {

        ext2_dir_entry *entry = (ext2_dir_entry *)((uint8_t *)block + offset);

        if (entry->rec_len == 0)
          return -ERROR_FILESYSTEM;
        if (entry->inode == 0) {
          if (entry->rec_len >= needed) {
            entry->inode = new_inode;
            entry->name_len = name_len;
            entry->file_type = file_type;

            memcpy(entry->name, name, name_len);

            if (!write_block(parent->i_block[b], block))
              return -ERROR_STORAGE_DRIVER;

            return -NO_ERROR;
          }
        } else {
          uint16_t actual = 8 + ((entry->name_len + 3) & ~3);

          uint16_t available = entry->rec_len - actual;

          if (available >= needed) {

            uint16_t old_rec_len = entry->rec_len;

            entry->rec_len = actual;

            offset += actual;

            ext2_dir_entry *new_entry =
                (ext2_dir_entry *)((uint8_t *)block + offset);

            new_entry->inode = new_inode;
            new_entry->rec_len = old_rec_len - actual;
            new_entry->name_len = name_len;
            new_entry->file_type = file_type;

            memcpy(new_entry->name, name, name_len);

            if (!write_block(parent->i_block[b], block))
              return -ERROR_STORAGE_DRIVER;

            return NO_ERROR;
          }
        }

        offset += entry->rec_len;
      }
    }
  }

  return -ERROR_NO_SPACE;
}

uint32_t lookup_name(const char *name, const ext2_inodes *parent) {
  uint16_t block[BLOCK_SIZE / 2];

  for (int b = 0; b < 12; b++) {
    if (parent->i_block[b] == 0)
      break;

    if (!read_block(parent->i_block[b], block))
      return 0;
    uint32_t offset = 0;

    while (offset < BLOCK_SIZE) {
      ext2_dir_entry *entry = (ext2_dir_entry *)((uint8_t *)block + offset);

      if (entry->inode != 0 && entry->name_len == strlen(name) &&
          memcmp(name, entry->name, entry->name_len) == 0) {
        return entry->inode; // Found matching file or directory inode!
      }

      if (entry->rec_len == 0)
        break;
      offset += entry->rec_len;
    }
  }

  return 0; // Not found
}

int resolve_path(const char *path, uint32_t *out_inode_num) {

  if (!path || path[0] != '/')
    return -ERROR_DIR_NOT_FOUND;

  uint32_t current_ino = 2;
  ext2_inodes current_inode = fs.root_inode;
  int big_good = 0;
  int p = 0;

  for (int i = 0; i < MAX_PATH_DEPTH; i++) {
    for (; path[p] != '\0'; p++) {

      if (path[p] != '/')
        break;
    }

    // Check if current inode is actually a directory (0x4000 bit mask)
    if ((current_inode.i_mode & 0xF000) != 0x4000) {
      return -ERROR_DIR_NOT_FOUND; // Tried to traverse through a regular file
    }

    if (path[p] == '\0') {
      if (i == 0) {
        if (out_inode_num)
          *out_inode_num = 2;
        return NO_ERROR;
      } else if (i > 0) {
        big_good = 1;
        break;
      } else {
        return -UNEXPECTED_ERROR;
      }
    }

    char name[MAX_FILENAME + 1] = "";
    int good = 0;
    for (int j = 0; j <= MAX_FILENAME; j++) {
      if (path[p + j] == '/') {
        p += j + 1;
        name[j] = '\0';
        good = 1;
        break;
      }
      if (path[p + j] == '\0') {
        p += j;
        name[j] = '\0';
        big_good = 1;
        good = 1;
        break;
      }
      name[j] = path[p + j];
    }
    if (good == 0)
      return -ERROR_FILENAME_TOO_BIG;

    uint32_t next_ino = lookup_name(name, &current_inode);
    if (next_ino == 0) {
      return -ERROR_FILE_NOT_FOUND; // Segment not found
    }

    current_ino = next_ino;
    if (!read_inode(current_ino, &current_inode))
      return -ERROR_STORAGE_DRIVER;

    if (big_good)
      break;
  }
  if (!big_good)
    return -ERROR_PATH_EXEEDED_MAX_DEPTH;

  if (out_inode_num)
    *out_inode_num = current_ino;

  return NO_ERROR;
}

int split_parent_child(const char *path, char *parent_path, char *name,
                       bool *is_root) {
  *is_root = false;

  if (!path || path[0] != '/')
    return -ERROR_DIR_NOT_FOUND;

  int len = strlen(path);
  while (len > 1 && path[len - 1] == '/')
    len--;

  if (len == 1) {
    *is_root = true;
    return NO_ERROR;
  }

  int last_slash = -1;
  for (int i = len - 1; i >= 0; i--) {
    if (path[i] == '/') {
      last_slash = i;
      break;
    }
  }

  if (last_slash == -1)
    return -ERROR_DIR_NOT_FOUND;

  int child_len = len - (last_slash + 1);
  if (child_len <= 0)
    return -ERROR_DIR_NOT_FOUND;
  if (child_len > MAX_FILENAME)
    return -ERROR_FILENAME_TOO_BIG;

  if (last_slash == 0) {
    parent_path[0] = '/';
    parent_path[1] = '\0';
  } else {
    if (last_slash >= PARENT_PATH_MAX)
      return -ERROR_FILENAME_TOO_BIG;
    memcpy(parent_path, path, last_slash);
    parent_path[last_slash] = '\0';
  }

  memcpy(name, path + last_slash + 1, child_len);
  name[child_len] = '\0';

  return NO_ERROR;
}

int mount_ext2() {
  if (!read_superblock(&fs.sb)) {
    kerror("Error: Failed to read superblock\n");
    return -1; // this is kind of useless now but its here so if i have a
               // different way to handle these errors
  }
  if (fs.sb.s_magic != 0xEF53) {
    kerror("Error: Not a valid ext2 filesystem (magic: 0x%x)\n", fs.sb.s_magic);
    return -1;
  }
  uint32_t count = (fs.sb.s_blocks_count + fs.sb.s_blocks_per_group - 1) /
                   fs.sb.s_blocks_per_group;
  fs.gdt = kcalloc(count, sizeof(ext2_blockgroup));
  if (fs.gdt == NULL) {
    kerror("Error: Failed to allocate space for the group discriptor");
    return -1;
  }

  for (uint32_t i = 0; i < count; i++) {
    if (!read_groupblock(i, &fs.gdt[i])) {
      kerror("Error: Failed to read group block %u\n", i);
      return -1;
    }
  }

  if (!read_inode(2, &fs.root_inode)) {
    kerror("Error: Failed to read root inode\n");
    return -1;
  }

  printf("Mounted ext2 filesystem: succefully\n");
  return 1;
}

int init_ext2() {
  return mount_ext2();
  // TODO: create the standard files and directories architecture here
}

int mkdir_ext2(const char *path) {

  char parent_path[PARENT_PATH_MAX];
  char child_name[MAX_FILENAME + 1];
  bool is_root;
  int err = split_parent_child(path, parent_path, child_name, &is_root);
  if (err != NO_ERROR)
    return err;
  if (is_root)
    return -ERROR_DIR_ALREADY_EXIST;

  ext2_inodes *parent_dir;
  uint32_t parent_inode_num;
  err = resolve_path(parent_path, &parent_inode_num);
  if (err != NO_ERROR)
    return err;

  ext2_icache_t *inode = inode_get(parent_inode_num);
  if (!inode)
    return -ERROR_OUT_OF_MEMORY;

  parent_dir = &inode->inode;

  if ((parent_dir->i_mode & 0xF000) != 0x4000) {
    inode_put(inode);
    return -ERROR_INVALID_PATH;
  }

  if (lookup_name(child_name, parent_dir) != 0) {
    inode_put(inode);
    return -ERROR_DIR_ALREADY_EXIST;
  }

  uint32_t new_inode_num = allocate_inode();
  if (new_inode_num == 0) {
    inode_put(inode);
    return -ERROR_NO_SPACE;
  }

  uint32_t dir_block_num = allocate_block();
  if (dir_block_num == 0) {
    inode_put(inode);
    free_inode(new_inode_num);
    return -ERROR_NO_SPACE;
  }

  ext2_inodes new_inode;
  memset(&new_inode, 0, sizeof(ext2_inodes));
  new_inode.i_mode = 0x41ED; // Directory (0x4000) + 0755
  new_inode.i_size = BLOCK_SIZE;
  new_inode.i_links_count = 2; // '.' and parent entry
  new_inode.i_blocks = BLOCK_SIZE / 512;
  new_inode.i_block[0] = dir_block_num;

  uint16_t dir_buf[BLOCK_SIZE / 2];
  memset(dir_buf, 0, BLOCK_SIZE);

  ext2_dir_entry *dot = (ext2_dir_entry *)dir_buf;
  dot->inode = new_inode_num;
  dot->rec_len = 12;
  dot->name_len = 1;
  dot->file_type = 2; // Directory
  memcpy(dot->name, ".", 1);

  ext2_dir_entry *dotdot = (ext2_dir_entry *)((uint8_t *)dir_buf + 12);
  dotdot->inode = parent_inode_num;
  dotdot->rec_len = BLOCK_SIZE - 12;
  dotdot->name_len = 2;
  dotdot->file_type = 2; // Directory
  memcpy(dotdot->name, "..", 2);

  if (!write_block(dir_block_num, dir_buf)) {
    inode_put(inode);
    free_block(dir_block_num);
    free_inode(new_inode_num);
    return -ERROR_STORAGE_DRIVER;
  }

  err = make_dir_entry(child_name, new_inode_num, parent_dir, 2);
  if (err != NO_ERROR) {
    inode_put(inode);
    free_block(dir_block_num);
    free_inode(new_inode_num);
    return err;
  }

  parent_dir->i_links_count++;
  uint32_t group = (new_inode_num - 1) / fs.sb.s_inodes_per_group;
  fs.gdt[group].bg_used_dirs_count++;

  if (!flush_gdt(group) || !write_inode(parent_inode_num, parent_dir) ||
      !write_inode(new_inode_num, &new_inode)) {
    inode_put(inode);
    return -ERROR_STORAGE_DRIVER;
  }
  inode_put(inode);

  return NO_ERROR;
}

int create_ext2(const char *path) {
  char parent_path[PARENT_PATH_MAX];
  char child_name[MAX_FILENAME + 1];
  bool is_root;
  int err = split_parent_child(path, parent_path, child_name, &is_root);
  if (err != NO_ERROR)
    return err;
  if (is_root)
    return -ERROR_FILE_ALREADY_EXIST;

  ext2_inodes *parent_dir;
  uint32_t parent_inode_num;
  err = resolve_path(parent_path, &parent_inode_num);
  if (err != NO_ERROR)
    return err;

  ext2_icache_t *inode = inode_get(parent_inode_num);
  if (!inode)
    return -ERROR_OUT_OF_MEMORY;

  parent_dir = &inode->inode;

  if ((parent_dir->i_mode & 0xF000) != 0x4000) {
    inode_put(inode);
    return -ERROR_INVALID_PATH;
  }

  if (lookup_name(child_name, parent_dir) != 0) {
    inode_put(inode);
    return -ERROR_FILE_ALREADY_EXIST;
  }

  uint32_t new_inode_num = allocate_inode();
  if (new_inode_num == 0) {
    inode_put(inode);
    return -ERROR_NO_SPACE;
  }

  ext2_inodes new_inode;
  memset(&new_inode, 0, sizeof(ext2_inodes));
  new_inode.i_mode = 0x81A4; // Regular file (0x8000) + 0644 permissions
  new_inode.i_size = 0;
  new_inode.i_links_count = 1;

  // add directory entry to parent (file_type = 1 for regular file)
  uint8_t ftype = 1;
  err = make_dir_entry(child_name, new_inode_num, parent_dir, ftype);
  if (err != NO_ERROR) {
    inode_put(inode);
    free_inode(new_inode_num);
    return err;
  }

  if (!write_inode(parent_inode_num, parent_dir) ||
      !write_inode(new_inode_num, &new_inode)) {
    inode_put(inode);
    return -ERROR_STORAGE_DRIVER;
  }
  inode_put(inode);

  return NO_ERROR;
}

int write_ext2(int fd, const uint8_t *data, size_t size) {
  if (fd < 0 || fd >= MAX_FILES || !open_files[fd].used)
    return -ERROR_FILESYSTEM;

  if (!(open_files[fd].flags & O_WRONLY))
    return -ERROR_FORBIDDEN;

  if (size == 0)
    return 0;

  ext2_inodes *inode = &open_files[fd].ic->inode;
  uint32_t inode_num = open_files[fd].ic->inode_num;

  if ((inode->i_mode & 0xF000) == 0x4000)
    return -ERROR_EXPECTED_FILE_FOUND_DIR;

  off_t write_start = open_files[fd].offset;
  uint64_t write_end = (uint64_t)write_start + size;

  size_t start_block = write_start / BLOCK_SIZE;
  size_t end_block = (write_end + BLOCK_SIZE - 1) / BLOCK_SIZE;

  if (end_block > 12 + PTRS_PER_BLOCK)
    return -ERROR_FILE_TOO_BIG;

  size_t bytes_remaining = size;
  size_t written = 0;
  size_t block_offset = write_start % BLOCK_SIZE;
  bool fresh[12 + PTRS_PER_BLOCK] = {false};

  uint32_t single_inderect[PTRS_PER_BLOCK];

  if (end_block > 12) {
    if (inode->i_block[12] == 0) {
      inode->i_block[12] = allocate_block();
      if (inode->i_block[12] == 0)
        return -ERROR_NO_SPACE;
      else {
        memset(single_inderect, 0, BLOCK_SIZE);
        if (!write_block(inode->i_block[12], (uint16_t *)single_inderect))
          return -ERROR_STORAGE_DRIVER;
      }
    }
  }
  if (inode->i_block[12] != 0)
    if (!read_block(inode->i_block[12], (uint16_t *)single_inderect))
      return -ERROR_STORAGE_DRIVER;
  for (size_t i = start_block; i < end_block; i++) {
    uint16_t block[BLOCK_SIZE / 2];
    uint32_t datablock_num;

    if (i < 12)
      datablock_num = inode->i_block[i];
    else if (i < 12 + PTRS_PER_BLOCK) {
      if (!get_single_inderect(single_inderect, i - 12, &datablock_num))
        return -ERROR_FILESYSTEM;
    } else
      return -ERROR_FILE_TOO_BIG;

    if (datablock_num == 0) {
      datablock_num = allocate_block();
      if (datablock_num == 0) {
        for (size_t j = start_block; j < i; j++) {
          if (fresh[j]) {
            if (j < 12) {
              free_block(inode->i_block[j]);
              inode->i_block[j] = 0;
            } else if (j < 12 + PTRS_PER_BLOCK) {
              uint32_t block_to_free;
              if (!get_single_inderect(single_inderect, j - 12, &block_to_free))
                return -ERROR_FILESYSTEM;
              free_block(block_to_free);
              put_single_inderect(single_inderect, inode->i_block[12], j - 12,
                                  0);
            }
          }
        }
        return -ERROR_NO_SPACE;
      }
      if (i < 12)
        inode->i_block[i] = datablock_num;
      else if (i < 12 + PTRS_PER_BLOCK) {
        if (!put_single_inderect(single_inderect, inode->i_block[12], i - 12,
                                 datablock_num))
          return -ERROR_FILESYSTEM;
      } else
        return -ERROR_FILE_TOO_BIG;
      fresh[i] = true;
    }

    size_t space_in_block = BLOCK_SIZE - block_offset;
    size_t chunk =
        (bytes_remaining < space_in_block) ? bytes_remaining : space_in_block;

    if (chunk < BLOCK_SIZE) {
      if (fresh[i]) {
        memset(block, 0, BLOCK_SIZE);
      } else {
        if (!read_block(datablock_num, block))
          return -ERROR_STORAGE_DRIVER;
      }
    }

    memcpy((uint8_t *)block + block_offset, data + written, chunk);

    if (!write_block(datablock_num, block))
      return -ERROR_STORAGE_DRIVER;

    bytes_remaining -= chunk;
    written += chunk;
    block_offset = 0;
  }

  if (write_end > inode->i_size)
    inode->i_size = (uint32_t)write_end;

  uint32_t used_blocks = 0;
  for (size_t i = 0; i < 12 + PTRS_PER_BLOCK; i++) {
    uint32_t block_num = 0;
    if (i < 12) {
      block_num = inode->i_block[i];
    } else if (i < 12 + PTRS_PER_BLOCK) {
      if (inode->i_block[12] == 0)
        break;
      get_single_inderect(single_inderect, i - 12, &block_num);
    }
    if (block_num != 0)
      used_blocks++;
  }
  if (inode->i_block[12] != 0)
    used_blocks++;
  inode->i_blocks = used_blocks * (BLOCK_SIZE / 512);

  if (!write_inode(inode_num, inode))
    return -ERROR_STORAGE_DRIVER;

  open_files[fd].offset += written;
  return written;
}

int read_ext2(int fd, uint8_t *buffer, size_t size) {
  if (fd < 0 || fd >= MAX_FILES || !open_files[fd].used)
    return -ERROR_FILESYSTEM;

  if (!(open_files[fd].flags & O_RDONLY))
    return -ERROR_FORBIDDEN;

  ext2_inodes *inode = &open_files[fd].ic->inode;

  // Verify target is a regular file, not a directory
  if ((inode->i_mode & 0xF000) == 0x4000)
    return -ERROR_EXPECTED_FILE_FOUND_DIR;

  off_t read_start = open_files[fd].offset;

  if (read_start >= inode->i_size)
    return 0; // EOF

  size_t bytes_to_read = size;
  uint64_t read_end = (uint64_t)bytes_to_read + read_start;

  if (read_end > inode->i_size) {
    read_end = inode->i_size;
    bytes_to_read = read_end - read_start;
  }

  if (bytes_to_read == 0)
    return 0;

  size_t start_block = read_start / BLOCK_SIZE;
  size_t end_block = (read_end + BLOCK_SIZE - 1) / BLOCK_SIZE;

  if (end_block > 12 + PTRS_PER_BLOCK)
    return -ERROR_FILE_TOO_BIG;

  uint32_t single_inderect[PTRS_PER_BLOCK];

  size_t bytes_remaining = bytes_to_read;
  size_t offset = 0;
  size_t block_offset = read_start % BLOCK_SIZE;

  if (end_block >= 12) {
    if (inode->i_block[12] != 0) {
      if (!read_block(inode->i_block[12], (uint16_t *)single_inderect))
        return -ERROR_STORAGE_DRIVER;
    } else {
      memset(single_inderect, 0, BLOCK_SIZE);
    }
  }

  for (size_t i = start_block; i < end_block; i++) {
    size_t space_in_block = BLOCK_SIZE - block_offset;
    size_t chunk =
        (bytes_remaining < space_in_block) ? bytes_remaining : space_in_block;

    uint32_t block_num = 0;

    if (i < 12) {
      block_num = inode->i_block[i];
    } else if (i < 12 + PTRS_PER_BLOCK) {
      if (!get_single_inderect(single_inderect, i - 12, &block_num))
        return -ERROR_FILESYSTEM;
    } else {
      return -ERROR_FILE_TOO_BIG;
    }

    if (block_num == 0) {
      memset(buffer + offset, 0, chunk);
    } else {
      uint16_t block[BLOCK_SIZE / 2]; // 1024-byte buffer
      if (!read_block(block_num, block))
        return -ERROR_STORAGE_DRIVER;

      memcpy(buffer + offset, (uint8_t *)block + block_offset, chunk);
    }

    bytes_remaining -= chunk;
    offset += chunk;
    block_offset = 0;
  }

  open_files[fd].offset += bytes_to_read;
  return bytes_to_read;
}

int truncate_inode_ext2(uint32_t inode_num, ext2_inodes *inode, size_t length) {
  if ((inode->i_mode & 0xF000) == 0x4000)
    return -ERROR_EXPECTED_FILE_FOUND_DIR;

  if (length > BLOCK_SIZE * (12 + PTRS_PER_BLOCK))
    return -ERROR_FILE_TOO_BIG;

  if (length > inode->i_size) {
    inode->i_size = length;
    if (!write_inode(inode_num, inode))
      return -ERROR_STORAGE_DRIVER;
    return NO_ERROR;
  }

  if (length == inode->i_size)
    return NO_ERROR;

  size_t start = (length + BLOCK_SIZE - 1) / BLOCK_SIZE;

  uint32_t inderect_block[PTRS_PER_BLOCK];

  if (inode->i_block[12] != 0) {
    if (!read_block(inode->i_block[12], (uint16_t *)inderect_block))
      return -ERROR_STORAGE_DRIVER;
  } else {
    memset(inderect_block, 0, BLOCK_SIZE);
  }

  for (size_t i = start; i < 12 + PTRS_PER_BLOCK; i++) {
    uint32_t block_num;
    if (i < 12)
      block_num = inode->i_block[i];
    else if (i < 12 + PTRS_PER_BLOCK) {
      if (!get_single_inderect(inderect_block, i - 12, &block_num))
        return -ERROR_FILESYSTEM;
    } else {
      block_num = 0;
    }
    if (block_num != 0) {
      if (!free_block(block_num))
        return -ERROR_STORAGE_DRIVER;
      if (i < 12)
        inode->i_block[i] = 0;
      else if (i < 12 + PTRS_PER_BLOCK)
        put_single_inderect(inderect_block, inode->i_block[12], i - 12, 0);
      inode->i_blocks -= BLOCK_SIZE / 512;
    }
  }

  if (start <= 12 && inode->i_block[12] != 0) {
    if (!free_block(inode->i_block[12]))
      return -ERROR_STORAGE_DRIVER;
    inode->i_block[12] = 0;
    inode->i_blocks -= BLOCK_SIZE / 512;
  }

  size_t tail = length % BLOCK_SIZE;

  if (tail != 0) {
    uint32_t block_num;
    if (start - 1 < 12)
      block_num = inode->i_block[start - 1];
    else if (start - 1 < 12 + PTRS_PER_BLOCK) {
      if (!get_single_inderect(inderect_block, (start - 1) - 12, &block_num))
        return -ERROR_FILESYSTEM;
    } else {
      block_num = 0;
    }
    if (block_num != 0) {
      uint16_t block[BLOCK_SIZE / 2];
      if (!read_block(block_num, block))
        return -ERROR_STORAGE_DRIVER;
      memset((uint8_t *)block + tail, 0, BLOCK_SIZE - tail);
      if (!write_block(block_num, block))
        return -ERROR_STORAGE_DRIVER;
    }
  }

  inode->i_size = length;
  if (!write_inode(inode_num, inode))
    return -ERROR_STORAGE_DRIVER;
  return NO_ERROR;
}

int truncate_ext2(const char *path, size_t length) {
  ext2_inodes *inode;
  uint32_t inode_num;
  int err = resolve_path(path, &inode_num);

  if (err != NO_ERROR)
    return err;

  ext2_icache_t *cached_inode = inode_get(inode_num);
  if (!cached_inode)
    return -ERROR_OUT_OF_MEMORY;

  inode = &cached_inode->inode;

  err = truncate_inode_ext2(inode_num, inode, length);
  inode_put(cached_inode);
  return err;
}

int ftruncate_ext2(int fd, size_t length) {
  if (fd < 0 || fd >= MAX_FILES || !open_files[fd].used)
    return -ERROR_FILESYSTEM;

  if (!(open_files[fd].flags & O_WRONLY))
    return -ERROR_FORBIDDEN;

  ext2_inodes *inode = &open_files[fd].ic->inode;
  uint32_t inode_num = open_files[fd].ic->inode_num;

  int err = truncate_inode_ext2(inode_num, inode, length);
  if (err != NO_ERROR)
    return err;

  return NO_ERROR;
}

int open_ext2(const char *path, uint32_t flags) {
  uint32_t inode_num;

  if (!flags)
    return -ERROR_FORBIDDEN;

  int err = resolve_path(path, &inode_num);

  if (err == -ERROR_FILE_NOT_FOUND && (flags & O_CREATE)) {
    err = create_ext2(path);
    if (err != NO_ERROR)
      return err;
    err = resolve_path(path, &inode_num);
  }

  if (err != NO_ERROR)
    return err;

  ext2_icache_t *cached_inode = inode_get(inode_num);
  if (!cached_inode)
    return -ERROR_OUT_OF_MEMORY;

  ext2_inodes *inode = &cached_inode->inode;

  if (flags & O_WRONLY) {
    if ((inode->i_mode & 0xF000) == 0x4000)
      return -ERROR_EXPECTED_FILE_FOUND_DIR;

    if (flags & O_TRUNC) {
      err = truncate_inode_ext2(inode_num, inode, 0);
      if (err != NO_ERROR) {
        inode_put(cached_inode);
        return err;
      }
    }
  }

  for (int i = 0; i < MAX_FILES; i++) {
    if (!open_files[i].used) {
      open_files[i].ic = cached_inode;
      open_files[i].offset = 0;
      open_files[i].flags = flags;
      open_files[i].used = true;

      return i;
    }
  }
  inode_put(cached_inode);

  return -ERROR_IDK;
}

bool is_open(uint32_t inode_num) {
  for (int i = 0; i < MAX_FILES; i++) {
    if (open_files[i].used && open_files[i].ic->inode_num == inode_num)
      return true;
  }
  return false;
}

int remove_dir_ext2(const char *path) {
  char parent_path[PARENT_PATH_MAX];
  char dir_name[MAX_FILENAME + 1];
  bool is_root;
  int err = split_parent_child(path, parent_path, dir_name, &is_root);
  if (err != NO_ERROR)
    return err;
  if (is_root)
    return -ERROR_FORBIDDEN;

  if ((strlen(dir_name) == 1 && dir_name[0] == '.') ||
      (strlen(dir_name) == 2 && dir_name[0] == '.' && dir_name[1] == '.'))
    return -ERROR_INVALID_PATH;

  ext2_inodes *parent;
  uint32_t parent_num;
  err = resolve_path(parent_path, &parent_num);
  if (err != NO_ERROR)
    return err;

  ext2_icache_t *inode = inode_get(parent_num);
  if (!inode)
    return -ERROR_OUT_OF_MEMORY;

  parent = &inode->inode;

  if ((parent->i_mode & 0xF000) != 0x4000) {
    inode_put(inode);
    return -ERROR_INVALID_PATH;
  }

  uint32_t target_inode_num = lookup_name(dir_name, parent);
  if (target_inode_num == 0) {
    inode_put(inode);
    return -ERROR_DIR_NOT_FOUND;
  } else if (target_inode_num == 2) {
    inode_put(inode);
    return -ERROR_FORBIDDEN;
  } else if (is_open(target_inode_num)) {
    inode_put(inode);
    return -ERROR_FORBIDDEN;
  }

  ext2_inodes directory_inode;
  if (!read_inode(target_inode_num, &directory_inode)) {
    inode_put(inode);
    return -ERROR_STORAGE_DRIVER;
  }

  // Verify target is a directory
  if ((directory_inode.i_mode & 0xf000) != 0x4000) {
    inode_put(inode);
    return -ERROR_NOT_A_DIR;
  }

  uint16_t block[BLOCK_SIZE / 2];

  for (int b = 0; b < 12; b++) {
    if (directory_inode.i_block[b] == 0)
      break;

    if (!read_block(directory_inode.i_block[b], block)) {
      inode_put(inode);
      return -ERROR_STORAGE_DRIVER;
    }

    int offset = 0;
    while (offset < BLOCK_SIZE) {
      ext2_dir_entry *entry = (ext2_dir_entry *)((uint8_t *)block + offset);

      if (entry->rec_len == 0)
        break;

      if (entry->inode != 0) {
        if (!(entry->name_len == 1 && entry->name[0] == '.') &&
            !(entry->name_len == 2 && entry->name[0] == '.' &&
              entry->name[1] == '.')) {
          inode_put(inode);
          return -ERROR_DIR_NOT_EMPTY;
        }
      }

      offset += entry->rec_len;
    }
  }

  int entry_removed = 0;
  for (int b = 0; b < 12 && !entry_removed; b++) {
    if (parent->i_block[b] == 0)
      break;

    if (!read_block(parent->i_block[b], block)) {
      inode_put(inode);
      return -ERROR_STORAGE_DRIVER;
    }

    int offset = 0;
    ext2_dir_entry *prev_entry = NULL;

    while (offset < BLOCK_SIZE) {
      ext2_dir_entry *entry = (ext2_dir_entry *)((uint8_t *)block + offset);

      if (entry->rec_len == 0)
        break;

      if (entry->inode == target_inode_num &&
          entry->name_len == strlen(dir_name) &&
          strncmp(entry->name, dir_name, entry->name_len) == 0) {

        if (prev_entry != NULL) {
          prev_entry->rec_len += entry->rec_len;
        } else {
          entry->inode = 0;
        }

        if (!write_block(parent->i_block[b], block)) {
          inode_put(inode);
          return -ERROR_STORAGE_DRIVER;
        }

        entry_removed = 1;
        break;
      }

      prev_entry = entry;
      offset += entry->rec_len;
    }
  }

  if (!entry_removed) {
    inode_put(inode);
    return -ERROR_DIR_NOT_FOUND;
  }

  for (int b = 0; b < 12; b++) {
    if (directory_inode.i_block[b] == 0)
      break;
    if (!free_block(directory_inode.i_block[b])) {
      inode_put(inode);
      return -ERROR_STORAGE_DRIVER;
    }
    directory_inode.i_block[b] = 0;
  }

  parent->i_links_count--;
  if (!write_inode(parent_num, parent)) {
    inode_put(inode);
    return -ERROR_STORAGE_DRIVER;
  }

  uint32_t group = (target_inode_num - 1) / fs.sb.s_inodes_per_group;

  fs.gdt[group].bg_used_dirs_count--;
  if (!flush_gdt(group)) {
    inode_put(inode);
    return -ERROR_STORAGE_DRIVER;
  }

  directory_inode.i_blocks = 0;
  directory_inode.i_links_count = 0;
  directory_inode.i_dtime = 0x5F000000;
  if (!write_inode(target_inode_num, &directory_inode) ||
      !free_inode(target_inode_num)) {
    inode_put(inode);
    return -ERROR_STORAGE_DRIVER;
  }
  inode_put(inode);

  return NO_ERROR;
}

int reclaim_inode_ext2(uint32_t target_inode_num, ext2_inodes *target_inode) {

  uint32_t single_inderect[PTRS_PER_BLOCK];

  if (target_inode->i_block[12] != 0) {
    if (!read_block(target_inode->i_block[12], (uint16_t *)single_inderect))
      return -ERROR_STORAGE_DRIVER;
  } else {
    memset(single_inderect, 0, BLOCK_SIZE);
  }

  for (size_t k = 0; k < 12 + PTRS_PER_BLOCK; k++) {
    if (k < 12) {
      if (target_inode->i_block[k] != 0) {
        if (!free_block(target_inode->i_block[k]))
          return -ERROR_STORAGE_DRIVER;
        target_inode->i_block[k] = 0;
      }
    } else if (k < 12 + PTRS_PER_BLOCK) {
      uint32_t block_num;
      if (!get_single_inderect(single_inderect, k - 12, &block_num))
        return -ERROR_FILESYSTEM;
      if (block_num != 0) {
        if (!free_block(block_num))
          return -ERROR_STORAGE_DRIVER;
        if (!put_single_inderect(single_inderect, target_inode->i_block[12],
                                 k - 12, 0))
          return -ERROR_FILESYSTEM;
      }
    }
  }

  if (target_inode->i_block[12] != 0) {
    if (!free_block(target_inode->i_block[12]))
      return -ERROR_STORAGE_DRIVER;
    target_inode->i_block[12] = 0;
  }

  target_inode->i_dtime = 0x5F000000;
  target_inode->i_size = 0;
  target_inode->i_blocks = 0;
  if (!write_inode(target_inode_num, target_inode) ||
      !free_inode(target_inode_num)) {
    return -ERROR_STORAGE_DRIVER;
  }
  return NO_ERROR;
}

int unlink_ext2(const char *path) {
  char parent_path[PARENT_PATH_MAX];
  char file_name[MAX_FILENAME + 1];
  bool is_root;
  int err = split_parent_child(path, parent_path, file_name, &is_root);
  if (err != NO_ERROR)
    return err;
  if (is_root)
    return -ERROR_FORBIDDEN;

  ext2_inodes *parent;
  uint32_t parent_inode_num;
  err = resolve_path(parent_path, &parent_inode_num);
  if (err != NO_ERROR)
    return err;

  ext2_icache_t *inode = inode_get(parent_inode_num);
  if (!inode)
    return -ERROR_OUT_OF_MEMORY;

  parent = &inode->inode;

  if ((parent->i_mode & 0xF000) != 0x4000) {
    inode_put(inode);
    return -ERROR_INVALID_PATH;
  }

  uint16_t block[BLOCK_SIZE / 2];

  for (int b = 0; b < 12; b++) {
    if (parent->i_block[b] == 0)
      break;

    if (!read_block(parent->i_block[b], block)) {
      inode_put(inode);
      return -ERROR_STORAGE_DRIVER;
    }

    uint32_t offset = 0;
    ext2_dir_entry *prev_entry = NULL;

    while (offset < BLOCK_SIZE) {
      ext2_dir_entry *entry = (ext2_dir_entry *)((uint8_t *)block + offset);

      if (entry->rec_len == 0)
        break;

      if (entry->inode != 0 && entry->name_len == strlen(file_name) &&
          memcmp(file_name, entry->name, entry->name_len) == 0) {

        uint32_t target_inode_num = entry->inode;
        ext2_inodes target_inode;
        if (!read_inode(target_inode_num, &target_inode)) {
          inode_put(inode);
          return -ERROR_STORAGE_DRIVER;
        }

        if ((target_inode.i_mode & 0xf000) == 0x4000) {
          inode_put(inode);
          return -ERROR_EXPECTED_FILE_FOUND_DIR;
        }

        if (prev_entry != NULL) {
          prev_entry->rec_len += entry->rec_len;
        } else {
          entry->inode = 0;
        }

        if (!write_block(parent->i_block[b], block)) {
          inode_put(inode);
          return -ERROR_STORAGE_DRIVER;
        }

        target_inode.i_links_count--;

        if (target_inode.i_links_count == 0) {

          if (is_open(target_inode_num)) {
            ext2_icache_t *cached_target_inode = inode_get(target_inode_num);
            if (!cached_target_inode) {
              inode_put(inode);
              return -UNEXPECTED_ERROR; // file cleared in cache while still
                                        // open
            }
            cached_target_inode->unlinked = true;
            if (!write_inode(target_inode_num, &target_inode)) {
              inode_put(cached_target_inode);
              inode_put(inode);
              return -ERROR_STORAGE_DRIVER;
            }
            inode_put(cached_target_inode);
          } else {
            err = reclaim_inode_ext2(target_inode_num, &target_inode);
            if (err != NO_ERROR) {
              inode_put(inode);
              return err;
            }
          }
        } else {
          if (!write_inode(target_inode_num, &target_inode)) {
            inode_put(inode);
            return -ERROR_STORAGE_DRIVER;
          }
        }
        inode_put(inode);

        return NO_ERROR;
      }

      prev_entry = entry;
      offset += entry->rec_len;
    }
  }

  inode_put(inode);

  return -ERROR_FILE_NOT_FOUND;
}

off_t seek_ext2(int fd, off_t offset) {
  if (fd < 0 || fd >= MAX_FILES || !open_files[fd].used)
    return -ERROR_FILESYSTEM;
  open_files[fd].offset = offset;
  return offset;
}

int list_dir_ext2(const char *path, dir_info_t *out_entries, int max_entries) {
  ext2_inodes *parent;
  uint32_t inode_num;

  int err = resolve_path(path, &inode_num);
  if (err != NO_ERROR) {
    return err;
  }

  ext2_icache_t *inode = inode_get(inode_num);
  if (!inode)
    return -ERROR_OUT_OF_MEMORY;

  parent = &inode->inode;

  if ((parent->i_mode & 0xF000) != 0x4000) {
    inode_put(inode);
    return -ERROR_INVALID_PATH;
  }

  uint16_t block[BLOCK_SIZE / 2];
  int count = 0;

  for (int b = 0; b < 12; b++) {
    if (parent->i_block[b] == 0)
      break;

    if (!read_block(parent->i_block[b], block)) {
      inode_put(inode);
      return -ERROR_STORAGE_DRIVER;
    }

    uint32_t offset = 0;

    while (offset < BLOCK_SIZE) {
      ext2_dir_entry *entry = (ext2_dir_entry *)((uint8_t *)block + offset);

      if (entry->rec_len == 0)
        break;

      if (entry->inode != 0) {
        if (count >= max_entries) {
          inode_put(inode);
          return count; // Buffer full, return what we have
        }

        out_entries[count].inode = entry->inode;
        out_entries[count].file_type = entry->file_type;

        // Safely copy string name with null terminator
        memcpy(out_entries[count].name, entry->name, entry->name_len);
        out_entries[count].name[entry->name_len] = '\0';

        count++;
      }

      offset += entry->rec_len;
    }
  }
  inode_put(inode);

  return count;
}

int close_ext2(int fd) {
  if (fd < 0 || fd >= MAX_FILES || !open_files[fd].used)
    return -ERROR_FILESYSTEM;
  int err = NO_ERROR;

  open_files[fd].used = false;
  inode_put(open_files[fd].ic);
  if (open_files[fd].ic->ref == 0 &&
      (open_files[fd].ic->unlinked ||
       open_files[fd].ic->inode.i_links_count == 0))
    if ((open_files[fd].ic->inode.i_mode & 0xF000) == 0x8000) {
      err = reclaim_inode_ext2(open_files[fd].ic->inode_num,
                               &open_files[fd].ic->inode);
    }
  open_files[fd].ic = NULL;
  return err;
}

int stat_ext2(const char *path) {
  if (!path || path[0] != '/')
    return -ERROR_INVALID_PATH;

  ext2_inodes inode;
  uint32_t inode_num;

  int err = resolve_path(path, &inode_num);
  if (err != NO_ERROR)
    return err;

  ext2_icache_t *cached_inode = inode_get(inode_num);
  if (!cached_inode)
    return -ERROR_OUT_OF_MEMORY;

  inode = cached_inode->inode;

  uint16_t type = inode.i_mode & 0xF000;
  inode_put(cached_inode);
  if (type == 0x8000)
    return 1; // Regular file

  if (type == 0x4000)
    return 2; // Directory

  return -ERROR_FILESYSTEM; // Unsupported inode type
}
