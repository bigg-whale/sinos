# SinOS build recipe. Run from inside WSL2 Ubuntu.
#
#   make          build sinos.iso (a bootable CD image: GRUB + our kernel)
#   make run      build, then boot it in QEMU
#   make check    print every tool's version
#   make clean    delete everything that was built

export PATH := $(HOME)/opt/cross/bin:$(PATH)

CC   := i686-elf-gcc
AS   := nasm
QEMU := qemu-system-i386

# -ffreestanding: no OS or C library exists underneath us
# -O2: optimise; -Wall -Wextra: warn about anything suspicious
CFLAGS  := -std=gnu11 -ffreestanding -O2 -Wall -Wextra -Iinclude
# -nostdlib: don't link any C library; -lgcc: small helper routines gcc needs
LDFLAGS := -T linker.ld -ffreestanding -O2 -nostdlib

BUILD  := build
KERNEL := $(BUILD)/sinos.bin
ISO    := sinos.iso

OBJS := $(BUILD)/boot/boot.o $(BUILD)/kernel/kernel.o

TOOLS := $(CC) $(AS) $(QEMU) grub-mkrescue grub-file xorriso gdb git

.PHONY: all run check clean

all: $(ISO)

# Assemble .asm -> .o
$(BUILD)/%.o: %.asm
	@mkdir -p $(dir $@)
	$(AS) -f elf32 $< -o $@

# Compile .c -> .o
$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Link all .o files into one kernel, then check GRUB will accept it.
$(KERNEL): $(OBJS) linker.ld
	$(CC) $(LDFLAGS) -o $@ $(OBJS) -lgcc
	grub-file --is-x86-multiboot $@ && echo "Multiboot header OK."

# Copy the kernel next to grub.cfg and pack the folder into a bootable .iso.
$(ISO): $(KERNEL) iso/boot/grub/grub.cfg
	cp $(KERNEL) iso/boot/sinos.bin
	grub-mkrescue -o $@ iso 2>/dev/null
	@echo "Built $@"

run: $(ISO)
	$(QEMU) -cdrom $(ISO)

check:
	@for t in $(TOOLS); do \
		command -v $$t >/dev/null || { echo "MISSING: $$t"; exit 1; }; \
		printf '%-16s %s\n' "$$t" "$$($$t --version 2>&1 | head -1)"; \
	done
	@echo "Toolchain OK."

clean:
	rm -rf $(BUILD) $(ISO) iso/boot/sinos.bin
