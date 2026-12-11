#ifndef ELF_H
#define ELF_H

#include <stdint.h>

#include <stdint.h>

#define EI_NIDENT 16

typedef struct {
  unsigned char e_ident[EI_NIDENT]; // provides machine independing data to
                                    // identify and interpret the ELF file:
                                    // 0-3 bytes : the ELF magic bytes
                                    // 4 byte : provide the file class (32/64
                                    // bit) 5 byte : the data encoding of the
                                    // object file 6 byte : the ELF header
                                    // version number 7 byte :

  uint16_t e_type; // defines the file type: 0 = no file type,
                   // 1 = relocatable file,
                   // 2 = excutable file,
                   // 3 = shared object file,
                   // 4 = core file,
                   // 0xff00-0xffff = processor-specific

  uint16_t e_machine; // specifies the rquired the machine by the file
                      // value = 3 is i386 arch

  uint32_t e_version; // the version defined by the object file, 0 is invalid

  uintptr_t
      e_entry; // the starting virtual address of excution of the excutable

  uint32_t e_phoff; // the program header table's offset in the ELF file in
                    // bytes, 0 if the file dont have a program header table

  uint32_t e_shoff; // the section header tables's offset in the ELF file in
                    // bytes, 0 if the file dont have a section header table

  uint32_t e_flags; // processor-specific flags associated with the file

  uint16_t e_ehsize; // the ELF header's size in bytes

  uint16_t e_phentsize; // the size of one entry in the program header table
                        // (all entries are the same size)

  uint16_t e_phnum; // the number of entries in the program header table
                    // 0 if the file have no program header table

  uint16_t e_shentsize; // the size of one entry in the section header table
                        // (all entries are the same size)

  uint16_t e_shnum; // the number of entries in the section header table
                    // 0 if the file have no section header table

  uint16_t e_shstrndx; // the section header table index of the entry associated
                       // with the section name string table.

} Elf32_Ehdr;

typedef struct {
  uint32_t sh_name;
  uint32_t sh_type;
  uint32_t sh_flags;
  uintptr_t sh_addr;
  uint32_t sh_size;
  uint32_t sh_link;
  uint32_t sh_info;
  uint32_t sh_addralign;
  uint32_t sh_entsize;
} Elf32_Shdr;

typedef struct {
  uint32_t p_type;
  uint32_t p_offset;
  uint32_t p_vaddr;
  uint32_t p_paddr;
  uint32_t p_filesz;
  uint32_t p_memsz;
  uint32_t p_flags;
  uint32_t p_align;
} Elf32_Phdr;

#endif
