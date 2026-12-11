#include "elf.h"
#include "arch/i386/arch.h"
#include <fs/vfs.h>
#include <kernel/asmutils.h>
#include <kernel/elf.h>
#include <kernel/mmu.h>
#include <kernel/panic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <task/process.h>
#include <task/scheduler.h>
#include <task/task.h>

// e_ident bytes
#define EI_MAG0 0
#define EI_MAG1 1
#define EI_MAG2 2
#define EI_MAG3 3
#define EI_CLASS 4
#define EI_DATA 5
#define EI_VERSION 6
#define EI_PAD 7

// class types
#define ELFCLASSNONE 0
#define ELFCLASS32 1
#define ELFCLASS64 2

// data encoding
#define ELFDATANONE 0
#define ELFDATA2LSB 1
#define ELFDATA2MSB 2

// file type
#define ET_NONE 0
#define ET_REL 1
#define ET_EXEC 2
#define ET_DYN 3
#define ET_CORE 4

// machine
#define MT_NONE 0
#define MT_M32 1
#define MT_SPARC 2
#define MT_386 3
#define MT_68K 4
#define MT_88K 5
#define MT_860 6
#define MT_MIPS 7
#define MT_MIPS_RS4_BE 8

// segment type
#define PT_NULL 0
#define PT_LOAD 1
#define PT_DYNAMIC 2
#define PT_INTERP 3
#define PT_NOTE 4
#define PT_SHLIB 5
#define PT_PHDR 6

// program load state
#define PL_NONE 0
#define PL_DONE 1
#define PL_FS_HAVE_NONE 2
#define PL_MS_HAVE_NONE 3
#define PL_IS_A_BUM 4
#define PL_READ_IS_A_SCUM 5
#define PL_SEEK_IS_A_SCUM 6
#define PL_WHAT_IN_THE_MUN 7

static task_t *elf_owner = NULL;
static int depth = 0;
static wait_queue_t elf_wait = {0};

static void elf_lock(void) {
  uint32_t flags = irq_save();
  while (elf_owner != NULL && elf_owner != current_task)
    wait(&elf_wait);
  elf_owner = current_task;
  depth++;
  irq_restore(flags);
}

static void elf_unlock(void) {
  uint32_t flags = irq_save();

  if (elf_owner != current_task || depth <= 0) {
    irq_restore(flags);
    kerror("elf loader mutex ownership violation");
  }

  if (--depth == 0) {
    elf_owner = NULL;
    wake_all(&elf_wait);
  }

  irq_restore(flags);
}

int elf32_load_P(int fd, Elf32_Phdr program) {
  uint8_t buffer[PAGE_SIZE];
  uint32_t file_size = program.p_filesz;
  uint32_t mem_size = program.p_memsz;
  uint32_t offset = program.p_offset;
  uint32_t vaddr = program.p_vaddr;

  if (vaddr >= KERNEL_VMA || mem_size > KERNEL_VMA - vaddr)
    return PL_IS_A_BUM;

  if (file_size == 0)
    if (mem_size == 0)
      return PL_DONE;
  if (mem_size < file_size)
    return PL_MS_HAVE_NONE; // it can have some though

  uint32_t bytes_to_write = file_size;
  uint32_t bytes_written = 0;
  uint8_t *entry = NULL;
  int loops = (file_size + PAGE_SIZE - 1) / PAGE_SIZE;
  int err = seek(fd, offset);
  if (err < 0)
    return PL_SEEK_IS_A_SCUM;
  for (int i = 0; i < loops; i++) {
    size_t size = bytes_to_write;
    if (bytes_to_write >= PAGE_SIZE)
      size = PAGE_SIZE;
    err = read(fd, buffer, size);
    if (err < 0)
      return PL_READ_IS_A_SCUM;
    if ((size_t)err != size)
      return PL_READ_IS_A_SCUM;
    bytes_to_write -= err;
    mem_size -= err;
    entry = (uint8_t *)(vaddr + bytes_written);
    map_page(pmm_alloc_page(), entry, 0x2);
    memcpy(entry, buffer, err);
    if (bytes_to_write == 0 && mem_size > 0) {
      if (err <= PAGE_SIZE) {
        if (mem_size >= PAGE_SIZE - err) {
          memset(entry + err, 0, PAGE_SIZE - err);
          mem_size -= PAGE_SIZE - err;
        } else {
          memset(entry + err, 0, mem_size);
          mem_size = 0;
        }
      }
    }
    bytes_written +=
        PAGE_SIZE; // technically not the correct naming but who cares
  }

  if (mem_size > 0) {

    while (mem_size > 0) {
      if (entry)
        entry += PAGE_SIZE;
      else
        entry = (uint8_t *)vaddr;
      map_page(pmm_alloc_page(), entry, 0x2);
      uint32_t chunk = mem_size;
      if (chunk > PAGE_SIZE)
        chunk = PAGE_SIZE;

      memset(entry, 0, chunk);

      mem_size -= chunk;
    }
  }
  return PL_DONE;
}

elf_exec_t elf32_load(int fd) {
  elf_lock();
  elf_exec_t none_elf = {0, 0};
  uint8_t *raw_data = kmalloc(sizeof(Elf32_Ehdr));
  if (!raw_data) {
    printf("out of memory");
    elf_unlock();
    return none_elf;
  }
  int err = read(fd, raw_data, sizeof(Elf32_Ehdr));
  if (err < 0) {
    printf("couldn't load elf file, error code return %d\n", -err);
    elf_unlock();
    return none_elf;
  }
  Elf32_Ehdr *header = (Elf32_Ehdr *)raw_data;
  if (header->e_ident[EI_MAG0] != 0x7f || header->e_ident[EI_MAG1] != 'E' ||
      header->e_ident[EI_MAG2] != 'L' || header->e_ident[EI_MAG3] != 'F') {
    printf("the given file is not an elf\n");
    kfree(raw_data);
    elf_unlock();
    return none_elf;
  }

  if (header->e_ident[EI_CLASS] != ELFCLASS32) {
    printf("unsupported class, only 32 bit files are allowed");
    kfree(raw_data);
    elf_unlock();
    return none_elf;
  }

  if (header->e_version == 0 || header->e_ident[EI_VERSION] == 0)
    printf("Warning: invalid version of value 0\n");

  if (header->e_type != ET_EXEC) {
    printf("unsupported file type, only excutables are allowed\n");
    kfree(raw_data);
    elf_unlock();
    return none_elf;
  }

  uint32_t entry = header->e_entry;

  uint32_t phoff = header->e_phoff;
  uint16_t phentsize = header->e_phentsize;
  uint16_t phnum = header->e_phnum;

  err = seek(fd, phoff);
  if (err < 0) {
    printf("unexpected error from function seek to offset %d\n", phoff);
    kfree(raw_data);
    elf_unlock();
    return none_elf;
  }

  kfree(raw_data);

  uint8_t *raw_data2 = kmalloc(phentsize * phnum);
  if (!raw_data2) {
    printf("out of memory");
    elf_unlock();
    return none_elf;
  }
  err = read(fd, raw_data2, phentsize * phnum);
  if (err < 0) {
    printf("unexpected error couldnt read section header table\n");
    kfree(raw_data2);
    elf_unlock();
    return none_elf;
  }

  uint32_t current_cr3 = read_cr3();
  uint32_t cr3 = address_space_create();
  if (!cr3) {
    printf("cannot create new address space");
    kfree(raw_data2);
    elf_unlock();
    return none_elf;
  }
  load_cr3(cr3);
  for (int i = 0; i < phnum; i++) {
    Elf32_Phdr *program = (Elf32_Phdr *)(raw_data2 + i * phentsize);
    if (program->p_type == PT_LOAD) {
      err = elf32_load_P(fd, *program);
      if (err != PL_DONE) {
        printf("error while loading program");
        load_cr3(current_cr3);
        kfree(raw_data2);
        // address_space_destroy(cr3);
        elf_unlock();
        return none_elf;
      }
    }
  }
  kfree(raw_data2);
  load_cr3(current_cr3);

  elf_exec_t elf = {.entry = entry, .cr3 = cr3};
  elf_unlock();

  return elf;
}

void elf32h_read(int fd) {
  uint8_t *raw_data = kmalloc(sizeof(Elf32_Ehdr));
  int err = read(fd, raw_data, sizeof(Elf32_Ehdr));
  if (err < 0) {
    printf("couldn't load elf file, error code return %d\n", -err);
    return;
  }
  Elf32_Ehdr *header = (Elf32_Ehdr *)raw_data;
  printf("magic                 = %x %c %c %c\n", header->e_ident[EI_MAG0],
         header->e_ident[EI_MAG1], header->e_ident[EI_MAG2],
         header->e_ident[EI_MAG3]);
  if (header->e_ident[EI_CLASS] == ELFCLASSNONE)
    printf("class                 = NONE\n");
  else if (header->e_ident[EI_CLASS] == ELFCLASS32)
    printf("class                 = ELF32\n");
  else if (header->e_ident[EI_CLASS] == ELFCLASS64)
    printf("class                 = ELF64\n");
  else
    printf(
        "class                 = idk since when they added 128 bit support to "
        "elf\n");

  if (header->e_ident[EI_DATA] == ELFDATANONE)
    printf("data                  = NONE\n");
  else if (header->e_ident[EI_DATA] == ELFDATA2MSB)
    printf("data                  = DATA2MSB\n");
  else if (header->e_ident[EI_DATA] == ELFDATA2LSB)
    printf("data                  = DATA2LSB\n");
  else
    printf("data                  = this gotta be currupted\n");

  if (header->e_type == ET_NONE)
    printf("type                  = NONE\n");
  else if (header->e_type == ET_REL)
    printf("type                  = Relocatable file\n");
  else if (header->e_type == ET_EXEC)
    printf("type                  = Executable file\n");
  else if (header->e_type == ET_DYN)
    printf("type                  = Shared object file\n");
  else if (header->e_type == ET_CORE)
    printf("type                  = Core file\n");
  else
    printf("type                  = idk\n");

  if (header->e_machine == MT_NONE)
    printf("machine               = NONE\n");
  else if (header->e_machine == MT_M32)
    printf("machine               = AT&T WE 32100\n");
  else if (header->e_machine == MT_SPARC)
    printf("machine               = SPARC\n");
  else if (header->e_machine == MT_386)
    printf("machine               = Intel Architecture\n");
  else if (header->e_machine == MT_68K)
    printf("machine               = Motorala 68000\n");
  else if (header->e_machine == MT_88K)
    printf("machine               = Motorala 88000\n");
  else if (header->e_machine == MT_860)
    printf("machine               = Intel 80860\n");
  else if (header->e_machine == MT_MIPS)
    printf("machine               = MIPS RS3000 Big-Endian\n");
  else if (header->e_machine == MT_68K)
    printf("machine               = MIPS RS4000 Big-Endian\n");
  else
    printf("machine               = idk\n");

  printf("version               = %d\n", header->e_version);
  printf("entry                 = %x\n", header->e_entry);
  printf("PHT offset            = %x\n", header->e_phoff);
  printf("SHT offset            = %x\n", header->e_shoff);
  printf("flags                 = %x\n", header->e_flags);
  printf("header size           = %d\n", header->e_ehsize);
  printf("program header size   = %d\n", header->e_phentsize);
  printf("program headers total = %d\n", header->e_phnum);
  printf("section header size   = %d\n", header->e_shentsize);
  printf("section headers total = %d\n", header->e_shnum);
}
