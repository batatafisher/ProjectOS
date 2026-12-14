CC?= i686-elf-gcc
CFLAGS= -ffreestanding -nostdlib -O2 -g -Wall -Wextra -static
LIBS= -lc -lgcc

LINKER= user.ld
CRT0 = $(DESTDIR)$(LIBDIR)/crt0.o

PREFIX?=/usr/local
EXEC_PREFIX?=$(PREFIX)
LIBDIR?=$(EXEC_PREFIX)/lib

SRCDIR= src
DESTDIR?= ../sysroot
BINDIR= bin
SRCS= $(wildcard $(SRCDIR)/*.c)
ELFS= $(patsubst $(SRCDIR)/%.c,$(BINDIR)/%.elf,$(SRCS))

.PHONY: all clean install install-headers

all: $(ELFS)

$(BINDIR)/%.elf: $(SRCDIR)/%.c $(LINKER) $(CRT0) | $(BINDIR)
	$(CC) $(CFLAGS) -T $(LINKER) $(CRT0) $< -o $@ $(LIBS)

$(BINDIR):
	mkdir -p $@

install-headers:
	# Nothing to install, but keeps headers.sh happy

install: all
	mkdir -p $(DESTDIR)/bin
	cp $(ELFS) $(DESTDIR)/bin/

clean:
	rm -rf $(BINDIR)
