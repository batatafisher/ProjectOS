#include "fs/vfs.h"
#include "kernel/elf.h"
#include "task/scheduler.h"
#include "task/task.h"
#include <arch/i386/multiboot1.h>
#include <arch/i386/usermode.h>
#include <drivers/init_drivers.h>
#include <input/keyboard.h>
#include <kernel/asmutils.h>
#include <kernel/gdt.h>
#include <kernel/idt.h>
#include <kernel/mmu.h>
#include <kernel/panic.h>
#include <kernel/pic.h>
#include <kernel/shell.h>
#include <kernel/tty.h>
#include <stdint.h>
#include <stdlib.h>
#include <task/process.h>

const char init_path[20] = {"/bin/testv2.elf"};

void kernel_shell(void *args) {
  while (1) {
    run_shell();
    hlt();
  }
}

void init_bootstrap() {
  int fd = open(init_path, O_RDONLY);
  if (fd < 0)
    kerror("open failed at init task with error code: %d", fd);
  elf_exec_t elf;
  elf = elf32_load(fd);
  if (elf.entry == 0 && elf.cr3 == 0)
    kerror("loading of init file failed");
  uint32_t prev_cr3 = current_proc->cr3;
  uint32_t flags = irq_save();
  current_proc->cr3 = elf.cr3;
  load_cr3(current_proc->cr3);
  new_user_stack(current_proc, current_task);
  // address_space_destroy(prev_cr3);
  irq_restore(flags);
  close(fd);
  enter_usermode(elf.entry, current_task->user_stack_top - 64);
}

static task_t boot_task;

void kernel_main(uint32_t magic, uint32_t mbi_phys) {
  cli();

  init_gdt();
  init_PIC(0x20, 0x28);
  init_idt();
  init_tty();
  multiboot_info_t *mbi = init_multiboot1(magic, mbi_phys);
  if (mbi == NULL) {
    kerror("bad multiboot info");
  }
  init_vmm();
  init_pmm(mbi);
  init_heap();

  init_shell();

  init_drivers(1000);
  if (init_fs() < 0)
    abort(); // there is no reason for the os to continue without a file system
  init_processes();
  init_scheduler(&boot_task);

  /*if (new_task(kernel_proc, kernel_shell, NULL) < 0)
    kerror("shell task creation failed"); */

  uint32_t new_cr3 = address_space_create();
  if (new_cr3 == 0)
    kerror("couldn't create new address space for init process");
  proc_t *init_proc = create_process_32(new_cr3, NULL);
  if (new_task(init_proc, init_bootstrap, NULL) < 0)
    kerror("init task creation failed");

  sti();

  while (1)
    hlt();
}
