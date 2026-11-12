# SinOS build recipe. Run from inside WSL2 Ubuntu.
# Milestone 0: nothing to compile yet, so `make` just proves every tool is installed.

export PATH := $(HOME)/opt/cross/bin:$(PATH)

CC   := i686-elf-gcc
LD   := i686-elf-ld
AS   := nasm
QEMU := qemu-system-i386

TOOLS := $(CC) $(LD) $(AS) $(QEMU) grub-mkrescue xorriso gdb git

.PHONY: all check qemu-test

all: check

# Fails with a clear message if any tool is missing.
check:
	@for t in $(TOOLS); do \
		command -v $$t >/dev/null || { echo "MISSING: $$t"; exit 1; }; \
		printf '%-16s %s\n' "$$t" "$$($$t --version 2>&1 | head -1)"; \
	done
	@echo "Toolchain OK."

# Opens an empty virtual PC. With no disk it should say "No bootable device".
qemu-test:
	$(QEMU)
