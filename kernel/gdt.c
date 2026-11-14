/*
 * gdt.c: builds SinOS's own Global Descriptor Table and switches to it.
 *
 * Until now we were borrowing the GDT that GRUB set up for itself. The
 * interrupt code (coming next) looks segments up in the GDT, so we need
 * one that we own and whose numbers we know.
 */

#include <stdint.h>
#include "gdt.h"

/*
 * One line of the table: exactly 8 bytes, in the layout the CPU expects.
 * The layout is odd for historical reasons: "base" (where the segment
 * starts) and "limit" (how big it is) are each chopped into pieces.
 *
 * "packed" tells the compiler: do not add any padding between fields.
 */
struct gdt_entry {
    uint16_t limit_low;   /* size, lowest 16 bits */
    uint16_t base_low;    /* start address, lowest 16 bits */
    uint8_t  base_mid;    /* start address, next 8 bits */
    uint8_t  access;      /* who may use it, and for what */
    uint8_t  granularity; /* top 4 bits: flags. low 4 bits: rest of size */
    uint8_t  base_high;   /* start address, top 8 bits */
} __attribute__((packed));

/* What we hand to the CPU: "the table is this big and lives here". */
struct gdt_pointer {
    uint16_t limit;       /* size of the table in bytes, minus 1 */
    uint32_t base;        /* address of the table */
} __attribute__((packed));

static struct gdt_entry   gdt[3];
static struct gdt_pointer gdt_ptr;

/* Fill in one line of the table. */
static void gdt_set_entry(int i, uint32_t base, uint32_t limit,
                          uint8_t access, uint8_t flags)
{
    gdt[i].base_low    = base & 0xFFFF;
    gdt[i].base_mid    = (base >> 16) & 0xFF;
    gdt[i].base_high   = (base >> 24) & 0xFF;
    gdt[i].limit_low   = limit & 0xFFFF;
    gdt[i].granularity = ((limit >> 16) & 0x0F) | (flags & 0xF0);
    gdt[i].access      = access;
}

void gdt_init(void)
{
    /* Entry 0: null. All zeros. The CPU insists on it. */
    gdt_set_entry(0, 0, 0, 0, 0);

    /*
     * Entries 1 and 2 both cover all memory: start 0, size 0xFFFFF units.
     * Flags 0xC0 = "units are 4 KiB" + "32-bit segment", so
     * 0x100000 units x 4 KiB = 4 GB.
     *
     * The access byte, in switches (8 4 2 1 | 8 4 2 1):
     *   0x9A = 1001 1010 = present, ring 0, CODE, readable
     *   0x92 = 1001 0010 = present, ring 0, DATA, writable
     * The only difference is the one switch that says code vs data.
     */
    gdt_set_entry(1, 0, 0xFFFFF, 0x9A, 0xC0);   /* 0x08: kernel code */
    gdt_set_entry(2, 0, 0xFFFFF, 0x92, 0xC0);   /* 0x10: kernel data */

    gdt_ptr.limit = sizeof(gdt) - 1;
    gdt_ptr.base  = (uint32_t)&gdt;

    /*
     * Three things C has no words for, so a few lines of assembly:
     *
     * 1. lgdt: "CPU, your table is now this one."
     * 2. ljmp: a "far jump". The code segment register (CS) cannot be
     *    written directly; the only way to change it is to jump somewhere
     *    while naming the new segment. We jump to the very next line,
     *    so nothing moves, but CS becomes 0x08.
     * 3. Load 0x10 into the data segment registers (DS, ES, FS, GS)
     *    and the stack segment register (SS).
     */
    __asm__ volatile (
        "lgdt %0\n"
        "ljmp $0x08, $1f\n"
        "1:\n"
        "mov $0x10, %%ax\n"
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        "mov %%ax, %%ss\n"
        : : "m"(gdt_ptr) : "eax", "memory");
}
