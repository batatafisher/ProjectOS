#include "task/scheduler.h"
#include "task/task.h"
#include <arch/i386/multiboot1.h>
#include <drivers/init_drivers.h>
#include <fs/ext2.h>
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
#include <stdio.h>
#include <stdlib.h>

void kernel_shell(void *args) {
  while (1) {
    run_shell();
    hlt();
  }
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

  if (new_task(&kernel_proc, kernel_shell, NULL) < 0)
    kerror("shell task creation failed");

  sti();

  while (1)
    hlt();
}
