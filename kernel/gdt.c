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

/*
 * The TSS ("task state segment"). An old CPU feature with 26 fields; we
 * use exactly two of them:
 *
 *   ss0, esp0: "when an interrupt arrives while a ring-3 program is
 *              running, switch to THIS stack before doing anything."
 *
 * Why: the CPU must save eip, cs, eflags somewhere when an interrupt
 * fires. It cannot trust the program's own stack (the program could point
 * esp anywhere, even into kernel memory). So it switches to a stack the
 * kernel chose. Every task has its own kernel stack, so the scheduler
 * updates esp0 on every task switch (see schedule() in task.c).
 */
struct tss {
    uint32_t prev_tss;
    uint32_t esp0;        /* kernel stack pointer to load on ring 3 -> 0 */
    uint32_t ss0;         /* kernel stack segment to load (0x10) */
    uint32_t unused[22];  /* esp1 ... gs, ldt: features we do not use */
    uint16_t trap;
    uint16_t iomap_base;  /* where the I/O permission map is (we have none) */
} __attribute__((packed));

static struct gdt_entry   gdt[6];
static struct gdt_pointer gdt_ptr;
static struct tss         tss;

void tss_set_kernel_stack(uint32_t esp0)
{
    tss.esp0 = esp0;
}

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

    /*
     * Entries 3 and 4: the same two segments again, but for ring 3.
     *   0xFA = 1111 1010 = present, RING 3, code, readable
     *   0xF2 = 1111 0010 = present, RING 3, data, writable
     * Only the two "ring" switches differ from 0x9A / 0x92 (00 -> 11).
     * A program is in ring 3 exactly when its CS register names entry 3.
     */
    gdt_set_entry(3, 0, 0xFFFFF, 0xFA, 0xC0);   /* 0x18: user code */
    gdt_set_entry(4, 0, 0xFFFFF, 0xF2, 0xC0);   /* 0x20: user data */

    /*
     * Entry 5 describes where the TSS lives (not a memory area for code
     * or data). 0x89 = present, ring 0, "32-bit TSS". Size in bytes.
     * iomap_base = size of the TSS means "there is no I/O permission
     * map", so ring 3 may not use any I/O port.
     */
    tss.ss0        = GDT_KERNEL_DATA;
    tss.esp0       = 0;                 /* set by the scheduler */
    tss.iomap_base = sizeof(tss);
    gdt_set_entry(5, (uint32_t)&tss, sizeof(tss) - 1, 0x89, 0x00);  /* 0x28 */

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
        /* 4. ltr: "CPU, your TSS is GDT entry 5 (selector 0x28)." */
        "mov $0x28, %%ax\n"
        "ltr %%ax\n"
        : : "m"(gdt_ptr) : "eax", "memory");
}
