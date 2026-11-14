/* linker.ld: tells the linker how to arrange the kernel file in memory. */

/* Execution starts at _start in boot.asm. */
ENTRY(_start)

SECTIONS
{
    /* Put the kernel at 1 MiB. Memory below that is crowded with old PC
       stuff (the BIOS, and 0xB8000 the screen), so 1 MiB is the
       conventional safe place, and where GRUB loads Multiboot kernels. */
    . = 1M;

    /* A label for "where our kernel begins in memory". The memory manager
       needs it to mark the kernel's own frames as taken, so nobody hands
       out the memory our own code is sitting in. */
    kernel_start = .;

    /* Code. The Multiboot header goes FIRST so GRUB finds it early. */
    .text BLOCK(4K) : ALIGN(4K)
    {
        *(.multiboot)
        *(.text)
    }

    /* Read-only data, e.g. the "Hello from SinOS" string. */
    .rodata BLOCK(4K) : ALIGN(4K)
    {
        *(.rodata*)
    }

    /* Variables that start with a value. */
    .data BLOCK(4K) : ALIGN(4K)
    {
        *(.data)
    }

    /* Variables that start as zero, including our 16 KiB stack. */
    .bss BLOCK(4K) : ALIGN(4K)
    {
        *(COMMON)
        *(.bss)
    }

    /* The first address AFTER the whole kernel image (code, data, bss,
       stack, and big arrays like the memory manager's bitmap). */
    kernel_end = .;
}
