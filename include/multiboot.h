/*
 * multiboot.h: the report GRUB hands us when it starts the kernel.
 *
 * Real-world picture: a moving company's handover sheet. Before GRUB
 * leaves, it gives us one sheet saying "here is how much memory the
 * machine has, and here is a map of which parts are real RAM and which
 * parts belong to the hardware". We have to read that sheet, because we
 * cannot just guess how much RAM there is.
 *
 * GRUB passes the address of this sheet in the ebx register, and boot.asm
 * passes it on to kernel_main(). The layout is fixed by the Multiboot 1
 * standard, so every field sits at an exact byte position. We only list
 * the fields we use, down to mmap_addr. Anything after that, we ignore.
 */

#ifndef SINOS_MULTIBOOT_H
#define SINOS_MULTIBOOT_H

#include <stdint.h>

/* If GRUB really started us, eax holds this number. */
#define MULTIBOOT_BOOTLOADER_MAGIC 0x2BADB002

/* Bits in the "flags" field. A set bit means "this part of the sheet is
 * filled in". We must check before trusting a field. */
#define MULTIBOOT_FLAG_MEM  (1 << 0)   /* mem_lower and mem_upper are valid */
#define MULTIBOOT_FLAG_MODS (1 << 3)   /* mods_count and mods_addr are valid */
#define MULTIBOOT_FLAG_MMAP (1 << 6)   /* mmap_length and mmap_addr are valid */

struct multiboot_info {
    uint32_t flags;          /* which of the fields below are valid */
    uint32_t mem_lower;      /* KiB of memory below 1 MiB */
    uint32_t mem_upper;      /* KiB of memory above 1 MiB */
    uint32_t boot_device;    /* (unused by us) */
    uint32_t cmdline;        /* (unused by us) */
    uint32_t mods_count;     /* how many modules (extra files) GRUB loaded */
    uint32_t mods_addr;      /* where the list of module entries starts */
    uint32_t syms[4];        /* (unused by us) symbol table info, 16 bytes */
    uint32_t mmap_length;    /* how many bytes the memory map takes */
    uint32_t mmap_addr;      /* where the memory map starts */
} __attribute__((packed));

/*
 * One line of the memory map: "from this address, this many bytes, are of
 * this kind". "packed" tells the compiler not to add any gaps between the
 * fields, because the layout comes from GRUB, not from us.
 *
 * Careful: "size" does NOT count itself. It is the size of the rest of the
 * entry. So to reach the next entry we move forward by size + 4.
 */
struct multiboot_mmap_entry {
    uint32_t size;           /* bytes in this entry AFTER this field */
    uint64_t base;           /* where this region starts */
    uint64_t length;         /* how many bytes long it is */
    uint32_t type;           /* 1 = free RAM, anything else = off limits */
} __attribute__((packed));

#define MULTIBOOT_MEMORY_AVAILABLE 1

/*
 * One loaded module: an extra file that GRUB copied into RAM for us (the
 * "module" line in grub.cfg). We use it for the RAM disk (initrd).
 * Real-world picture: a parcel the movers left in the hall next to the
 * handover sheet. The sheet lists where each parcel starts and ends.
 *
 * mods_addr points at an array of these, mods_count entries long.
 * The module occupies the bytes from mod_start up to (not including)
 * mod_end. All addresses are PHYSICAL.
 */
struct multiboot_module {
    uint32_t mod_start;      /* first byte of the module */
    uint32_t mod_end;        /* first byte AFTER the module */
    uint32_t string;         /* address of its name text (the grub.cfg line) */
    uint32_t reserved;       /* always 0 */
} __attribute__((packed));

#endif
