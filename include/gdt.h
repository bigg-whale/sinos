/*
 * gdt.h: the Global Descriptor Table.
 *
 * The GDT is the CPU's list of memory segments: "this area of memory
 * exists, and this is who may use it". SinOS started with three entries:
 *
 *   0x00  null         (the CPU requires entry 0 to be empty)
 *   0x08  kernel code  (all 4 GB, ring 0, may be executed)
 *   0x10  kernel data  (all 4 GB, ring 0, may be read and written)
 *
 * The numbers on the left are "selectors": how far into the table the
 * entry starts. Each entry is 8 bytes, so they go 0x00, 0x08, 0x10.
 */

#ifndef SINOS_GDT_H
#define SINOS_GDT_H

#include <stdint.h>

#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10

/*
 * Milestone 6 added three more entries:
 *   0x18  user code   (all 4 GB, ring 3)
 *   0x20  user data   (all 4 GB, ring 3)
 *   0x28  the TSS     (tells the CPU which kernel stack to use)
 *
 * The low two bits of a selector say which ring is ASKING for it. A
 * ring-3 program uses 0x18 + 3 = 0x1B and 0x20 + 3 = 0x23.
 */
#define GDT_USER_CODE   (0x18 | 3)
#define GDT_USER_DATA   (0x20 | 3)
#define GDT_TSS         0x28

/* Build our own GDT and tell the CPU to use it instead of GRUB's. */
void gdt_init(void);

/* "If an interrupt arrives during a ring-3 program, use this kernel
 * stack." The scheduler calls this on every task switch. */
void tss_set_kernel_stack(uint32_t esp0);

#endif
