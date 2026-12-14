DEFAULT_HOST!=../default-host.sh
HOST?=DEFAULT_HOST
HOSTARCH!=../target-triplet-to-arch.sh $(HOST)
NASM=nasm

CFLAGS?=-O2 -g
CPPFLAGS?=
LDFLAGS?=
NASMFLAGS?=
LIBS?=

CWFLAGS?=-Wall -Wextra -Wformat=2 -Wshadow
CSSPFLAGS?=-fstack-protector-strong

DESTDIR?=
PREFIX?=/usr/local
EXEC_PREFIX?=$(PREFIX)
BOOTDIR?=$(EXEC_PREFIX)/boot
INCLUDEDIR?=$(PREFIX)/include

CFLAGS:=$(CFLAGS) $(CWFLAGS) $(CSSPFLAGS) -ffreestanding 
CPPFLAGS:=$(CPPFLAGS) -D__is_kernel -Iinclude
LDFLAGS:=$(LDFLAGS)
NASMFLAGS:=$(NASMFLAGS) -f elf32
LIBS:=$(LIBS) -nostdlib -lk -lgcc

ARCHDIR=arch/$(HOSTARCH)
COMMANDSDIR=shell/commands

include $(ARCHDIR)/make.config
include $(COMMANDSDIR)/make.config


CFLAGS:=$(CFLAGS) $(KERNEL_ARCH_CFLAGS)
CPPFLAGS:=$(CPPFLAGS) $(KERNEL_ARCH_CPPFLAGS)
LDFLAGS:=$(LDFLAGS) $(KERNEL_ARCH_LDFLAGS)
LIBS:=$(LIBS) $(KERNEL_ARCH_LIBS)

MEMORY_OBJS=\
memory/mmu.o \
memory/vmm.o \
memory/pmm.o \

FILESYSTEM_OBJS=\
filesystem/ext2.o \
filesystem/vfs.o \
filesystem/pipe.o \

DRIVERS_OBJS=\
drivers/init_drivers.o \
drivers/keyboard.o \
drivers/pit.o \
drivers/ata.o \

TASK_OBJS=\
task/scheduler.o \
task/task.o \
task/process.o \

SHELL_OBJS=\
$(SHELL_COMMANDS_OBJS) \
shell/shell.o \

INPUT_OBJS=\
input/keyboard.o \
input/input.o \

TTY_OBJS=\
tty/tty.o \

LOADER_OBJS=\
loader/elf.o \

SYSCALL_OBJS=\
syscall/syscall.o \
syscall/fd_io/sys_read.o \
syscall/fd_io/sys_write.o \
syscall/fd_io/sys_close.o \
syscall/fd_io/sys_lseek.o \
syscall/fd_io/sys_exec.o \
syscall/fs/sys_open.o \
syscall/task/sys_exit.o \


KERNEL_OBJS=\
$(KERNEL_ARCH_OBJS) \
kernel/kernel.o \
kernel/panic.o \
$(DRIVERS_OBJS) \
$(MEMORY_OBJS) \
$(SYSCALL_OBJS) \
$(SHELL_OBJS) \
$(TTY_OBJS) \
$(LOADER_OBJS) \
$(INPUT_OBJS) \
$(FILESYSTEM_OBJS) \
$(TASK_OBJS) \

OBJS=\
$(ARCHDIR)/crti.o \
$(ARCHDIR)/crtbegin.o \
$(KERNEL_OBJS) \
$(ARCHDIR)/crtend.o \
$(ARCHDIR)/crtn.o \

LINK_LIST=\
$(LDFLAGS) \
$(ARCHDIR)/crti.o \
$(ARCHDIR)/crtbegin.o \
$(KERNEL_OBJS) \
$(LIBS) \
$(ARCHDIR)/crtend.o \
$(ARCHDIR)/crtn.o \

.PHONY: all clean install install-headers install-kernel
.SUFFIXES: .o .c .S .asm

all: projectos.kernel

projectos.kernel: $(OBJS) $(ARCHDIR)/linker.ld
	$(CC) -T $(ARCHDIR)/linker.ld -o $@ $(CFLAGS) $(LINK_LIST)
	grub-file --is-x86-multiboot projectos.kernel

$(ARCHDIR)/crtbegin.o $(ARCHDIR)/crtend.o:
	OBJ=`$(CC) $(CFLAGS) $(LDFLAGS) -print-file-name=$(@F)` && cp "$$OBJ" $@

.c.o:
	$(CC) -MD -c $< -o $@ -std=gnu11 $(CFLAGS) $(CPPFLAGS)

.S.o:
	$(CC) -MD -c $< -o $@ $(CFLAGS) $(CPPFLAGS)

.asm.o:
	$(NASM) $(NASMFLAGS) $< -o $@

clean:
	rm -f projectos.kernel
	rm -f $(OBJS) *.o */*.o */*/*.o
	rm -f $(OBJS:.o=.d) *.d */*.d */*/*.d

install: install-headers install-kernel

install-headers:
	mkdir -p $(DESTDIR)$(INCLUDEDIR)
	cp -R --preserve=timestamps include/. $(DESTDIR)$(INCLUDEDIR)/.

install-kernel: projectos.kernel
	mkdir -p $(DESTDIR)$(BOOTDIR)
	cp projectos.kernel $(DESTDIR)$(BOOTDIR)

-include $(OBJS:.o=.d)
