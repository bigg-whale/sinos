/* program.ld: how to lay out ONE program from programs/ (not the kernel).
 *
 * Every program is linked to start at 1 GiB (0x40000000), the beginning
 * of a process's private part of the address space (see paging.h). Two
 * programs can both use the same addresses because each runs in its own
 * address space. Each kind of section starts on a new 4 KiB page, so
 * code can be mapped read-only and data writable. */

ENTRY(_start)

SECTIONS
{
    . = 0x40000000;

    .text   ALIGN(4K) : { *(.text*) }
    .rodata ALIGN(4K) : { *(.rodata*) }
    .data   ALIGN(4K) : { *(.data*) }
    .bss    ALIGN(4K) : { *(.bss*) *(COMMON) }

    /DISCARD/ : { *(.comment) *(.eh_frame*) *(.note*) }
}
