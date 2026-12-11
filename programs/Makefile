CC ?= i686-elf-gcc
CFLAGS = -ffreestanding -nostdlib -O2 -g -Wall -Wextra -Ttext=0x400000
LIBS = -lc -lgcc

DESTDIR ?= ../sysroot/
BINDIR = bin
SRCS = $(wildcard *.c)
ELFS = $(patsubst %.c,$(BINDIR)/%.elf,$(SRCS))

.PHONY: all clean install install-headers

all: $(ELFS)

$(BINDIR)/%.elf: %.c | $(BINDIR)
	$(CC) $(CFLAGS) $< -o $@ $(LIBS)

$(BINDIR):
	mkdir -p $@

install-headers:
	# Nothing to install, but keeps headers.sh happy

install: all
	mkdir -p $(DESTDIR)/bin
	cp $(ELFS) $(DESTDIR)/bin/

clean:
	rm -rf $(BINDIR)
