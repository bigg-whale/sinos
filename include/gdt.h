/*
 * gdt.h: the Global Descriptor Table.
 *
 * The GDT is the CPU's list of memory segments: "this area of memory
 * exists, and this is who may use it". SinOS has three entries:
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

#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10

/* Build our own GDT and tell the CPU to use it instead of GRUB's. */
void gdt_init(void);

#endif
