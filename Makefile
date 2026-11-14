# SinOS build recipe. Run from inside WSL2 Ubuntu.
#
#   make          build sinos.iso (a bootable CD image: GRUB + our kernel)
#   make run      build, then boot it in QEMU (serial log shows in this terminal)
#   make log      boot with no window for 9 seconds, print only the serial log
#   make PANIC_TEST=1 run   same, but the kernel deliberately panics at the end
#   make DIVZERO_TEST=1 run   same, but the kernel divides by zero on purpose
#   make PAGEFAULT_TEST=1 run   same, but the kernel touches an unmapped address (page fault)
#   make shelltest   boot, type commands into the shell over the serial
#                    port, and print the log (an automatic test)
#   make check    print every tool's version
#   make clean    delete everything that was built (including the packed RAM disk)

export PATH := $(HOME)/opt/cross/bin:$(PATH)

CC   := i686-elf-gcc
AS   := nasm
QEMU := qemu-system-i386

# -ffreestanding: no OS or C library exists underneath us
# -O2: optimise; -Wall -Wextra: warn about anything suspicious
# -MMD -MP: note which .h files each .c uses, so editing a header rebuilds it
CFLAGS  := -std=gnu11 -ffreestanding -O2 -Wall -Wextra -Iinclude -MMD -MP
# -nostdlib: don't link any C library; -lgcc: small helper routines gcc needs
# --no-warn-rwx-segments: the ".user" area holds the ring-3 programs' code
# and data together, so it is readable, writable and runnable at once. The
# linker warns about that; for our small test programs it is on purpose.
LDFLAGS := -T linker.ld -ffreestanding -O2 -nostdlib -Wl,--no-warn-rwx-segments

BUILD  := build
ISO    := sinos.iso

# The panic test builds into its own folder and .iso, so it never mixes
# with the normal build.
ifdef PANIC_TEST
CFLAGS += -DPANIC_TEST
BUILD  := build-panic
ISO    := sinos-panic.iso
endif

# Same idea for the divide-by-zero test.
ifdef DIVZERO_TEST
CFLAGS += -DDIVZERO_TEST
BUILD  := build-divzero
ISO    := sinos-divzero.iso
endif

# And for the page fault test (touches memory that is not mapped).
ifdef PAGEFAULT_TEST
CFLAGS += -DPAGEFAULT_TEST
BUILD  := build-pagefault
ISO    := sinos-pagefault.iso
endif

KERNEL := $(BUILD)/sinos.bin

# The RAM disk ("initrd"): every file under initrd/ packed into one tar
# archive. GRUB loads it into memory next to the kernel (see grub.cfg:
# "module"). --format=ustar picks the simple classic tar layout that
# fs/ramfs.c can read. Owner and time fields are pinned so the archive
# does not change from run to run.
INITRD       := $(BUILD)/initrd.tar
INITRD_FILES := $(shell find initrd -type f 2>/dev/null)

# Milestone 8: separate user programs. Each file programs/NAME.c becomes
# its own ELF file, linked at 1 GiB with programs/program.ld (NOT into
# the kernel), and is packed into the RAM disk as /bin/NAME.
PROGRAMS     := hello crash
PROG_ELFS    := $(patsubst %,$(BUILD)/programs/%.elf,$(PROGRAMS))
PROG_LDFLAGS := -T programs/program.ld -ffreestanding -O2 -nostdlib
INITRD_STAGE := $(BUILD)/initrd-root

SRCS := boot/boot.asm \
        kernel/kernel.c kernel/panic.c kernel/gdt.c kernel/shell.c \
        kernel/idt.c kernel/isr.asm kernel/pic.c kernel/timer.c \
        drivers/vga.c drivers/serial.c drivers/keyboard.c \
        lib/string.c lib/printf.c \
        fs/vfs.c fs/ramfs.c \
        mm/pmm.c mm/paging.c mm/heap.c \
        proc/task.c proc/switch.asm proc/usermode.asm proc/syscall.c \
        proc/elf.c \
        user/programs.c
OBJS := $(patsubst %,$(BUILD)/%.o,$(basename $(SRCS)))

# -serial stdio: whatever SinOS sends to its serial port appears here
QEMU_FLAGS := -cdrom $(ISO) -serial stdio

TOOLS := $(CC) $(AS) $(QEMU) grub-mkrescue grub-file xorriso gdb git

.PHONY: all run log shelltest check clean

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
$(ISO): $(KERNEL) $(INITRD) iso/boot/grub/grub.cfg
	cp $(KERNEL) iso/boot/sinos.bin
	cp $(INITRD) iso/boot/initrd.tar
	grub-mkrescue -o $@ iso 2>/dev/null
	@echo "Built $@"

# Programs see only user/user.h (system calls), never the kernel's
# functions. -fno-pic: plain fixed addresses, which our loader expects.
$(BUILD)/programs/%.o: CFLAGS += -Iuser -fno-pic

# Link one program: start.o (calls main, then exit) + the program.
$(BUILD)/programs/%.elf: $(BUILD)/programs/%.o $(BUILD)/programs/start.o programs/program.ld
	$(CC) $(PROG_LDFLAGS) -o $@ $(BUILD)/programs/start.o $< -lgcc

# Pack the RAM disk: everything under initrd/, plus the programs in /bin.
# The files are copied to a staging folder first, then tar packs it.
$(INITRD): $(INITRD_FILES) $(PROG_ELFS)
	rm -rf $(INITRD_STAGE)
	mkdir -p $(INITRD_STAGE)/bin
	cp -r initrd/. $(INITRD_STAGE)/
	for p in $(PROGRAMS); do cp $(BUILD)/programs/$$p.elf $(INITRD_STAGE)/bin/$$p; done
	tar --format=ustar --numeric-owner --owner=0 --group=0 --mtime='2026-01-01' \
	    -C $(INITRD_STAGE) -cf $@ $$(cd $(INITRD_STAGE) && ls)

run: $(ISO)
	$(QEMU) $(QEMU_FLAGS)

# No window: boot for a few seconds (GRUB waits 3 s first), then stop.
# Useful for checking the serial log without watching the screen.
log: $(ISO)
	-timeout 9 $(QEMU) $(QEMU_FLAGS) -display none

# Boot with no window, type commands into the shell through the serial
# port, and print the whole serial log. See scripts/shell-test.sh.
shelltest: $(ISO)
	bash scripts/shell-test.sh $(ISO)

-include $(OBJS:.o=.d) $(wildcard $(BUILD)/programs/*.d)

check:
	@for t in $(TOOLS); do \
		command -v $$t >/dev/null || { echo "MISSING: $$t"; exit 1; }; \
		printf '%-16s %s\n' "$$t" "$$($$t --version 2>&1 | head -1)"; \
	done
	@echo "Toolchain OK."

clean:
	rm -rf build build-panic build-divzero build-pagefault \
	       sinos.iso sinos-panic.iso sinos-divzero.iso sinos-pagefault.iso \
	       iso/boot/sinos.bin iso/boot/initrd.tar
