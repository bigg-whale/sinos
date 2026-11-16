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
#   make disk     build build/sinos-disk.img (a raw hard-disk image that boots
#                 with our own two-stage bootloader, no GRUB)
#   make run-own  build the disk image, then boot it in QEMU
#   make log-own  boot the disk image with no window for 6 seconds, print the serial log
#   make owntest  like shelltest, but on the disk image
#   make DISK_TEST=1 run   same, but the kernel self-tests the data disk (FAT16)
#   make data-reset  rebuild build/sinos-data.img (the 2nd disk) from scratch
#   make data-fsck   check the data disk with fsck.fat
#   make shots    boot (GRUB path), start the game, save screenshots to build/shots
#   make shots-own  same, on our own bootloader's disk image
#   make check    print every tool's version
#   make clean    delete everything that was built (including the packed RAM disk)

# ~/opt/fattools: mkfs.fat, fsck.fat and mtools unpacked without root (see
# scripts/setup-toolchain.sh). Not needed once they are installed with apt.
FATTOOLS := $(HOME)/opt/fattools
export PATH := $(HOME)/opt/cross/bin:$(PATH):/sbin:/usr/sbin:$(FATTOOLS)/usr/bin:$(FATTOOLS)/usr/sbin:$(FATTOOLS)/sbin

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

# Disk driver / FAT16 self-test: the kernel tests the data disk on boot.
ifdef DISK_TEST
CFLAGS += -DDISK_TEST
BUILD  := build-disktest
ISO    := sinos-disktest.iso
endif

KERNEL := $(BUILD)/sinos.bin

# The data disk: a 16 MiB FAT16 image (no partition table) attached as the
# second hard disk (primary slave, IDE index 1). It lives in build/ whatever
# the variant, is built only when missing, and is NOT rebuilt when the kernel
# changes, so files the OS writes survive reboots. "make data-reset" wipes it.
DATA_IMG := build/sinos-data.img
DATA_DRIVE := -drive file=$(DATA_IMG),format=raw,if=ide,index=1,media=disk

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
        drivers/vga.c drivers/serial.c drivers/keyboard.c drivers/gfx.c kernel/game.c \
        lib/string.c lib/printf.c \
        kernel/lock.c \
        drivers/ata.c fs/fat16.c fs/fat16_test.c \
        fs/vfs.c fs/ramfs.c \
        mm/pmm.c mm/paging.c mm/heap.c \
        proc/task.c proc/switch.asm proc/usermode.asm proc/syscall.c \
        proc/elf.c \
        user/programs.c
OBJS := $(patsubst %,$(BUILD)/%.o,$(basename $(SRCS)))

# -serial stdio: whatever SinOS sends to its serial port appears here
# -boot d: start from the CD. Without it the BIOS tries hard disks first,
# and the data disk looks bootable to it (its sector 0 ends in 55 AA).
QEMU_FLAGS := -cdrom $(ISO) -boot d $(DATA_DRIVE) -serial stdio

TOOLS := $(CC) $(AS) $(QEMU) grub-mkrescue grub-file xorriso gdb git

# Our own bootloader (no GRUB). The disk image is laid out in 512-byte sectors:
#   sector 0                  stage 1 (the boot sector)
#   next STAGE2_SECTORS       stage 2
#   then                      the kernel, then the RAM disk (initrd)
STAGE2_SECTORS := 16
STAGE1 := $(BUILD)/boot/stage1.bin
STAGE2 := $(BUILD)/boot/stage2.bin
DISK   := $(BUILD)/sinos-disk.img
QEMU_DISK_FLAGS := -drive format=raw,file=$(DISK) $(DATA_DRIVE) -serial stdio

# Shell snippet that works out where things go on the disk, from the real
# file sizes. Sizes are rounded UP to whole sectors. Used by two recipes.
DISK_LAYOUT = ksize=$$(stat -c %s $(KERNEL)); isize=$$(stat -c %s $(INITRD)); \
	ksec=$$(( (ksize + 511) / 512 )); isec=$$(( (isize + 511) / 512 )); \
	klba=$$(( 1 + $(STAGE2_SECTORS) )); ilba=$$(( klba + ksec ))

.PHONY: all run log shelltest check clean disk run-own log-own owntest \
        data-reset data-fsck

all: $(ISO)

# Build the data disk only if the file is missing (no prerequisites on
# purpose). 16 MiB, FAT16 straight onto the whole image, 8.3 upper-case names.
# BIG.TXT byte i = 'A' + (i % 26), 10000 bytes, no newline.
$(DATA_IMG):
	@mkdir -p $(dir $@)
	rm -f $@
	truncate -s 16M $@
	mkfs.fat -F 16 -n SINDATA $@
	@tmp=$$(mktemp -d); \
	printf 'Hello from the SinOS data disk!\n' > $$tmp/HELLO.TXT; \
	awk 'BEGIN { for (i = 0; i < 10000; i++) printf "%c", 65 + (i % 26) }' > $$tmp/BIG.TXT; \
	printf 'delete me\n' > $$tmp/DELME.TXT; \
	printf 'A note inside a folder.\n' > $$tmp/NOTE.TXT; \
	mcopy -i $@ $$tmp/HELLO.TXT ::HELLO.TXT && \
	mcopy -i $@ $$tmp/BIG.TXT ::BIG.TXT && \
	mcopy -i $@ $$tmp/DELME.TXT ::DELME.TXT && \
	mmd -i $@ ::DOCS && \
	mcopy -i $@ $$tmp/NOTE.TXT ::DOCS/NOTE.TXT; \
	rc=$$?; rm -rf $$tmp; \
	[ $$rc -eq 0 ] || { rm -f $@; exit 1; }
	@echo "Built $@"

# Throw the data disk away and make a fresh one.
data-reset:
	rm -f $(DATA_IMG)
	$(MAKE) $(DATA_IMG)

# Check the data disk's FAT16 structures (read-only).
data-fsck: $(DATA_IMG)
	fsck.fat -n $(DATA_IMG)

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

run: $(ISO) $(DATA_IMG)
	$(QEMU) $(QEMU_FLAGS)

# No window: boot for a few seconds (GRUB waits 3 s first), then stop.
# Useful for checking the serial log without watching the screen.
log: $(ISO) $(DATA_IMG)
	-timeout 9 $(QEMU) $(QEMU_FLAGS) -display none

# Boot with no window, type commands into the shell through the serial
# port, and print the whole serial log. See scripts/shell-test.sh.
shelltest: $(ISO) $(DATA_IMG)
	bash scripts/shell-test.sh $(ISO)

# Stage 1 (boot sector) and stage 2: flat binaries, no linker needed.
$(STAGE1): boot/stage1.asm
	@mkdir -p $(dir $@)
	$(AS) -f bin -DSTAGE2_SECTORS=$(STAGE2_SECTORS) $< -o $@

# Stage 2 is told where the kernel and RAM disk sit on the disk.
$(STAGE2): boot/stage2.asm $(KERNEL) $(INITRD)
	@mkdir -p $(dir $@)
	$(DISK_LAYOUT); \
	$(AS) -f bin -DSTAGE2_SECTORS=$(STAGE2_SECTORS) \
	    -DKERNEL_LBA=$$klba -DKERNEL_SECTORS=$$ksec \
	    -DINITRD_LBA=$$ilba -DINITRD_SECTORS=$$isec -DINITRD_BYTES=$$isize \
	    $< -o $@

# Glue the pieces into one raw disk image, then pad it to whole MiB.
$(DISK): $(STAGE1) $(STAGE2) $(KERNEL) $(INITRD)
	@s1=$$(stat -c %s $(STAGE1)); s2=$$(stat -c %s $(STAGE2)); \
	[ "$$s1" -eq 512 ] || { echo "ERROR: $(STAGE1) is $$s1 bytes, must be exactly 512"; exit 1; }; \
	[ "$$s2" -eq $$(( $(STAGE2_SECTORS) * 512 )) ] || { echo "ERROR: $(STAGE2) is $$s2 bytes, must be exactly $$(( $(STAGE2_SECTORS) * 512 ))"; exit 1; }
	$(DISK_LAYOUT); \
	cat $(STAGE1) $(STAGE2) > $@; \
	dd if=$(KERNEL) of=$@ bs=512 seek=$$klba conv=notrunc status=none; \
	dd if=$(INITRD) of=$@ bs=512 seek=$$ilba conv=notrunc status=none; \
	size=$$(stat -c %s $@); \
	truncate -s $$(( (size + 1048575) / 1048576 * 1048576 )) $@
	@echo "Built $@"

disk: $(DISK)

run-own: $(DISK) $(DATA_IMG)
	$(QEMU) $(QEMU_DISK_FLAGS)

# No window: boot our own bootloader for a few seconds, print the serial log.
log-own: $(DISK) $(DATA_IMG)
	-timeout 6 $(QEMU) $(QEMU_DISK_FLAGS) -display none

# Same automatic shell test, but on the disk image.
owntest: $(DISK) $(DATA_IMG)
	bash scripts/shell-test.sh $(DISK)

# Screenshots of the graphics, to check by eye. See scripts/gfx-shot.sh.
shots: $(ISO) $(DATA_IMG)
	bash scripts/gfx-shot.sh $(ISO)

shots-own: $(DISK) $(DATA_IMG)
	bash scripts/gfx-shot.sh $(DISK)

-include $(OBJS:.o=.d) $(wildcard $(BUILD)/programs/*.d)

check:
	@for t in $(TOOLS); do \
		command -v $$t >/dev/null || { echo "MISSING: $$t"; exit 1; }; \
		printf '%-16s %s\n' "$$t" "$$($$t --version 2>&1 | head -1)"; \
	done
	@echo "Toolchain OK."

clean:
	rm -rf build build-panic build-divzero build-pagefault build-disktest \
	       sinos.iso sinos-panic.iso sinos-divzero.iso sinos-pagefault.iso \
	       sinos-disktest.iso \
	       iso/boot/sinos.bin iso/boot/initrd.tar
