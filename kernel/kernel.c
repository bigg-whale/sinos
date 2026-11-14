/*
 * kernel.c: the C side of SinOS. kernel_main() starts everything in order.
 *
 * Milestone 6: user mode and system calls. Five small programs run in
 * ring 3, where the CPU stops them from touching hardware or kernel
 * memory. They ask the kernel for things with "int 0x80". See
 * proc/syscall.c, proc/usermode.asm and user/programs.c.
 *
 * (Milestone 5 gave us tasks and the scheduler. Milestone 3 gave us the GDT, the IDT, the PIC, the timer and the
 * keyboard. Milestone 4 gave us the PMM, paging and the heap. They are
 * still started below, in the same order, with their self-tests.)
 */

#include <stdint.h>
#include "multiboot.h"
#include "vga.h"
#include "serial.h"
#include "kprintf.h"
#include "gdt.h"
#include "idt.h"
#include "pic.h"
#include "pmm.h"
#include "paging.h"
#include "heap.h"
#include "timer.h"
#include "keyboard.h"
#include "task.h"

/* ---- Milestone 6 demo ------------------------------------------------- */

/* The five ring-3 programs, in user/programs.c. */
void user_hello(void);
void user_cli(void);
void user_poke(void);
void user_trick(void);
void user_spin(void);

/* Set by linker.ld: the first and last address of the area that holds
 * the ring-3 programs. */
extern char user_start[], user_end[];

/* A kernel (ring 0) task, kept from Milestone 5, to show that ring-0 and
 * ring-3 tasks share the CPU through the same scheduler. */
static void task_counter(void)
{
    for (uint32_t n = 1; n <= 3; n++) {
        task_sleep(500);
        kprintf("[kernel counter %u]\n", n);
    }
}

/*
 * boot.asm passes us two things that GRUB left in registers:
 *   magic: must be 0x2BADB002, proof that GRUB (a Multiboot loader)
 *          started us. If not, the second value is garbage.
 *   mbi:   the address of GRUB's report about the machine (memory size,
 *          the memory map).
 */
void kernel_main(uint32_t magic, struct multiboot_info *mbi)
{
    /* Start the drivers first: everything after this can print. */
    serial_init();
    vga_init();

    vga_set_colour(YELLOW, BLUE);
    kprintf("Hello from SinOS");
    vga_set_colour(LIGHT_GREY, BLACK);
    kprintf(" - Milestone 6: user mode and system calls\n\n");

    if (magic != MULTIBOOT_BOOTLOADER_MAGIC)
        panic("Not started by a Multiboot loader (magic = %x).", magic);

    /* Swap GRUB's borrowed GDT for our own. */
    gdt_init();
    kprintf("GDT loaded.\n");

    /* Fill in the interrupt table, so CPU errors reach our code. */
    idt_init();
    kprintf("IDT loaded: 32 CPU exceptions have handlers.\n");

#ifdef DIVZERO_TEST
    /* Built only with: make DIVZERO_TEST=1. Divides by zero on purpose.
     * "volatile" hides both values from the compiler, so it cannot work the
     * answer out in advance and has to make the CPU really divide. */
    kprintf("About to divide by zero...\n");
    volatile int number = 42;
    volatile int zero = 0;
    volatile int result = number / zero;
    (void)result;
    kprintf("If you can read this, the exception did not fire.\n");
#endif

    /* Step 1 of Milestone 4: learn which frames of RAM are free. */
    pmm_init(mbi);

    /* Self-test: take two frames, look at them, give them back. If the
     * free count comes back to where it started, alloc and free agree. */
    uint32_t before = pmm_free_frames();
    uint32_t f1 = pmm_alloc_frame();
    uint32_t f2 = pmm_alloc_frame();
    kprintf("PMM test: got frames %x and %x\n", f1, f2);
    pmm_free_frame(f1);
    pmm_free_frame(f2);
    kprintf("PMM test: free frames %u -> %u after giving them back (%s)\n",
            before, pmm_free_frames(),
            pmm_free_frames() == before ? "OK" : "MISMATCH");

    /* Step 2 of Milestone 4: switch on paging. */
    paging_init();

    /*
     * Self-test: prove that a virtual address is NOT the same as the
     * physical address behind it. We take a free frame (a real room), put
     * it on the "card" 0xE0000000 (far from anything else), write through
     * the card, then read the same bytes back by the real room number.
     */
    uint32_t test_virt = 0xE0000000;
    uint32_t test_phys = pmm_alloc_frame();
    paging_map(test_virt, test_phys, PAGE_WRITE);

    volatile uint32_t *via_virtual  = (volatile uint32_t *)test_virt;
    volatile uint32_t *via_physical = (volatile uint32_t *)test_phys;
    *via_virtual = 0xCAFEBABE;
    kprintf("Paging test: virtual %x -> physical %x\n",
            test_virt, paging_get_phys(test_virt));
    kprintf("Paging test: wrote %x via virtual, read %x via physical (%s)\n",
            0xCAFEBABE, *via_physical,
            *via_physical == 0xCAFEBABE ? "OK" : "MISMATCH");

    paging_unmap(test_virt);
    pmm_free_frame(test_phys);
    kprintf("Paging test: after unmap, virtual %x leads to %x (0 = nothing)\n",
            test_virt, paging_get_phys(test_virt));

#ifdef PAGEFAULT_TEST
    /* Built only with: make PAGEFAULT_TEST=1. Touches an address that no
     * page maps, so the CPU raises exception 14 (page fault). "volatile"
     * stops the compiler from deleting a write it thinks is pointless. */
    kprintf("About to write to the unmapped address 0xDEAD0000...\n");
    volatile uint32_t *bad = (volatile uint32_t *)0xDEAD0000;
    *bad = 1;
    kprintf("If you can read this, the page fault did not fire.\n");
#endif

    /* Step 3 of Milestone 4: the heap (kmalloc and kfree). */
    heap_init();

    /*
     * Self-test. Take three blocks, give the middle one back, and ask for
     * another block of the same size: first fit should reuse the hole
     * the middle block left. Then free everything and check the heap is
     * empty again, and finally ask for more than one page to make the
     * heap grow.
     */
    void *a = kmalloc(100);
    void *b = kmalloc(200);
    void *c = kmalloc(300);
    kprintf("Heap test: a=%x b=%x c=%x\n", (uint32_t)a, (uint32_t)b, (uint32_t)c);

    kfree(b);
    void *d = kmalloc(200);
    kprintf("Heap test: freed b, then d=kmalloc(200) gave %x (%s b's old address)\n",
            (uint32_t)d, d == b ? "the same as" : "NOT the same as");

    kprintf("Heap test: used %u bytes before freeing everything\n",
            heap_used_bytes());
    kfree(a);
    kfree(c);
    kfree(d);
    kprintf("Heap test: used %u bytes after freeing everything, %u free\n",
            heap_used_bytes(), heap_free_bytes());

    uint32_t free_before_big = pmm_free_frames();
    uint8_t *big = kmalloc(10000);
    if (!big)
        panic("Heap test: kmalloc(10000) returned 0.");
    big[0] = 0x11;
    big[9999] = 0x22;
    kprintf("Heap test: 10000 bytes at %x, first=%x last=%x, took %u frames\n",
            (uint32_t)big, big[0], big[9999],
            free_before_big - pmm_free_frames());
    kfree(big);
    kprintf("Heap test: used %u bytes after freeing the big block\n",
            heap_used_bytes());

    /* Move hardware interrupts out of the way of CPU exceptions.
     * All 16 lines start silenced (masked). */
    pic_init();
    kprintf("PIC remapped: hardware interrupts now use numbers 32-47.\n");

#ifdef PANIC_TEST
    /* Built only with: make PANIC_TEST=1. Shows the panic screen. */
    panic("This is a test panic. The value was %x.", 0xDEADBEEF);
#endif

    /*
     * Start the timer. It will tick 100 times a second (every 10 ms).
     * timer_init() also lets IRQ 0 through the PIC. Then "sti" (set
     * interrupt flag) tells the CPU to start accepting hardware
     * interrupts, and the ticks begin to arrive.
     */
    timer_init(100);
    kprintf("Timer started: 100 ticks per second.\n");

    /*
     * Start the keyboard. Like the timer, it signs up for its IRQ line
     * (IRQ 1) and unmasks it. Nothing happens until "sti" below.
     */
    keyboard_init();
    kprintf("Keyboard ready.\n");

    /*
     * Multitasking (Milestone 5). task_init() turns the code running
     * right now into task 0.
     */
    task_init();

    /*
     * Milestone 6. Open the pages that hold the ring-3 programs to ring
     * 3. Every other page stays kernel-only. Then create the tasks: five
     * in ring 3 and one ordinary kernel task. They start on the first
     * timer tick after "sti".
     */
    paging_make_user((uint32_t)user_start, (uint32_t)user_end);
    kprintf("User programs live at %x - %x (open to ring 3).\n",
            (uint32_t)user_start, (uint32_t)user_end);

    task_create("kernel counter", task_counter);
    task_create_user("spin", user_spin);
    task_create_user("trick", user_trick);
    task_create_user("poke", user_poke);
    task_create_user("cli", user_cli);
    task_create_user("hello", user_hello);
    kprintf("Multitasking ready: %u tasks. Free frames: %u.\n",
            task_count(), pmm_free_frames());
    task_list();

    kprintf("Switching interrupts on. The tasks start now.\n");
    __asm__ volatile ("sti");

    /*
     * From now on kernel_main is task 0, the idle task. It must never
     * return: interrupts are on, and the code in boot.asm after us would
     * switch them off again.
     * "hlt" puts the CPU to sleep until the next interrupt arrives. The
     * interrupt is handled (and other tasks get their turns), the CPU
     * comes back here, and goes to sleep again. This saves power compared
     * to spinning in an empty loop.
     */
    int demo_done = 0;
    for (;;) {
        task_reap();    /* free the memory of tasks that have finished */

        if (!demo_done && task_count() == 1) {
            demo_done = 1;
            kprintf("\nAll tasks finished. SinOS is still running.\n"
                    "Heap in use: %u bytes. Free frames: %u.\n",
                    heap_used_bytes(), pmm_free_frames());
            task_list();
            kprintf("Type something: ");
        }

        __asm__ volatile ("hlt");
    }
}
