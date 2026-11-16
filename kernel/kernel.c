/*
 * kernel.c: the C side of SinOS. kernel_main() starts everything in order.
 *
 * Milestone 7: a file system. GRUB loads a RAM disk (a tar archive, the
 * "initrd") into memory. The VFS (fs/vfs.c) and the RAM file system
 * (fs/ramfs.c) let us list its files and read them with open/read/close.
 *
 * (Milestone 6 gave us user mode: five small programs run in ring 3,
 * where the CPU stops them from touching hardware or kernel memory. They
 * ask the kernel for things with "int 0x80". See proc/syscall.c,
 * proc/usermode.asm and user/programs.c. Milestone 5 gave us tasks and the scheduler. Milestone 3 gave us the GDT, the IDT, the PIC, the timer and the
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
#include "vfs.h"
#include "shell.h"
#include "string.h"
#include "ata.h"
#include "fat16.h"

/* ---- Milestone 7: the RAM disk and the file system --------------------- */

/* Where the RAM disk is: physical address and size, found from GRUB's
 * module list right after pmm_init(). 0 = no module. */
static uint32_t initrd_phys, initrd_size;

/* Where the kernel can READ the RAM disk (a virtual address; see
 * map_initrd). Filled in before the file system starts. */
static const uint8_t *initrd_virt;

/* A fingerprint of the RAM disk taken at boot and checked again at the
 * end, to prove nothing overwrote it in between. */
static uint32_t initrd_sum_at_boot;

/* Where we map the RAM disk if it sits above the identity-mapped part. */
#define INITRD_WINDOW 0xC0000000u
#define INITRD_MAX    (64u * 1024u * 1024u)

/* FNV-1a: a tiny, well-known way to turn bytes into one 32-bit number.
 * Change one byte and the number changes. */
static uint32_t fingerprint(const uint8_t *p, uint32_t n)
{
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

/*
 * Make the RAM disk readable by the kernel. Paging only identity-maps the
 * first 16 MiB. If GRUB put the module inside that, its physical address
 * works as it is. If it sits higher, then reading it would page-fault, so
 * we map its frames at INITRD_WINDOW (virtual != physical) and read it
 * through there.
 */
static int map_initrd(void)
{
    if (initrd_phys + initrd_size <= PAGING_IDENTITY_BYTES) {
        initrd_virt = (const uint8_t *)initrd_phys;
        kprintf("initrd: inside the identity-mapped area, read in place.\n");
        return 0;
    }
    if (initrd_size > INITRD_MAX) {
        kprintf("initrd: too big to map (%u bytes).\n", initrd_size);
        return -1;
    }
    uint32_t first = initrd_phys & 0xFFFFF000u;
    uint32_t last  = initrd_phys + initrd_size;
    for (uint32_t p = first; p < last; p += 4096)
        paging_map(INITRD_WINDOW + (p - first), p, PAGE_WRITE);
    initrd_virt = (const uint8_t *)(INITRD_WINDOW + (initrd_phys - first));
    kprintf("initrd: above 16 MiB, mapped at virtual %x.\n",
            (uint32_t)initrd_virt);
    return 0;
}

/* Build "dir/name" into out (dir may be empty for the root). */
static void join_path(char out[VFS_MAX_PATH], const char *dir, const char *name)
{
    size_t d = strnlen(dir, VFS_MAX_PATH - 2);
    memcpy(out, dir, d);
    out[d] = '/';
    strncpy(out + d + 1, name, VFS_MAX_PATH - d - 2);
    out[VFS_MAX_PATH - 1] = 0;
}

/* List a folder, then every folder inside it (recursion = a function that
 * calls itself, here once per level of folders). */
static void list_dir(const char *dir, int depth)
{
    char name[VFS_MAX_PATH];
    char full[VFS_MAX_PATH];
    struct vfs_stat st;

    if (depth > 8)
        return;
    for (uint32_t i = 0; vfs_readdir(dir, i, name, &st) == 0; i++) {
        /* Build the full path: folder + "/" + name ("/" itself needs no
         * extra slash). */
        if (strcmp(dir, "/") == 0)
            join_path(full, "", name);
        else
            join_path(full, dir, name);

        if (st.is_dir)
            kprintf("  dir   %s\n", full);
        else
            kprintf("  file  %u bytes  %s\n", st.size, full);

        if (st.is_dir)
            list_dir(full, depth + 1);
    }
}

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
    kprintf(" - Milestone 8: shell and program loader\n\n");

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

    /*
     * Milestone 7: did GRUB load a module (our RAM disk)? Flag bit 3 says
     * whether the module fields of the report are filled in. We read the
     * numbers NOW, before paging, while every address still means itself.
     * pmm_init() has already taken the module's frames out of the pool.
     */
    if ((mbi->flags & MULTIBOOT_FLAG_MODS) && mbi->mods_count > 0) {
        struct multiboot_module *m = (struct multiboot_module *)mbi->mods_addr;
        if (m[0].mod_end > m[0].mod_start) {
            initrd_phys = m[0].mod_start;
            initrd_size = m[0].mod_end - m[0].mod_start;
        }
    }
    if (initrd_phys) {
        kprintf("Module: initrd at physical %x, %u bytes (%u frames reserved).\n",
                initrd_phys, initrd_size,
                (initrd_size + FRAME_SIZE - 1) / FRAME_SIZE);

        /* Prove the frames are protected: not one of them may count as
         * free. This is the check that would catch the silent bug. */
        int safe = 1;
        for (uint32_t a = initrd_phys & 0xFFFFF000u;
             a < initrd_phys + initrd_size; a += FRAME_SIZE)
            if (pmm_frame_is_free(a))
                safe = 0;
        kprintf("Module: its frames are kept out of the free pool (%s)\n",
                safe ? "OK" : "FAIL");
    } else {
        kprintf("Module: none loaded (no RAM disk).\n");
    }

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

    /*
     * Milestone 7: the file system. Done BEFORE "sti", so that no task
     * runs while it is set up. (The ring-3 tasks and the heap, Milestone
     * 6 and 4, are already prepared above.)
     */
    vfs_init();
    if (initrd_phys && map_initrd() == 0 &&
        vfs_mount_ramfs(initrd_virt, initrd_size) == 0) {
        initrd_sum_at_boot = fingerprint(initrd_virt, initrd_size);
        kprintf("VFS: RAM disk mounted at /. Fingerprint %x.\n",
                initrd_sum_at_boot);

        kprintf("\nFiles on the RAM disk:\n");
        list_dir("/", 0);

        /* "cat": print /readme.txt by reading it 64 bytes at a time. Each
         * vfs_read moves the file's bookmark on, so the next call
         * continues where the last one stopped. */
        kprintf("\n--- /readme.txt ---\n");
        int fd = vfs_open("/readme.txt");
        if (fd < 0) {
            kprintf("(could not open /readme.txt)\n");
        } else {
            char chunk[65];
            int n;
            while ((n = vfs_read(fd, chunk, 64)) > 0) {
                chunk[n] = 0;               /* end the text so %s works */
                kprintf("%s", chunk);
            }
            vfs_close(fd);
        }
        kprintf("--- end ---\n\n");

        /* Self-tests: each line says OK or FAIL. */
        struct vfs_stat st;
        char tmp[16];
        kprintf("VFS test: open nonexistent file gives -1 (%s)\n",
                vfs_open("/nope.txt") == -1 ? "OK" : "FAIL");
        kprintf("VFS test: open the folder /docs for reading gives -1 (%s)\n",
                vfs_open("/docs") == -1 ? "OK" : "FAIL");
        kprintf("VFS test: NULL, empty and relative paths give -1 (%s)\n",
                (vfs_open(0) == -1 && vfs_open("") == -1 &&
                 vfs_open("readme.txt") == -1) ? "OK" : "FAIL");
        kprintf("VFS test: stat /docs is a folder, stat /hello.txt is a file (%s)\n",
                (vfs_stat("/docs", &st) == 0 && st.is_dir &&
                 vfs_stat("/hello.txt", &st) == 0 && !st.is_dir &&
                 st.size == 40) ? "OK" : "FAIL");

        int fd2 = vfs_open("/hello.txt");
        int total = 0, got;
        while ((got = vfs_read(fd2, tmp, sizeof tmp)) > 0)
            total += got;
        kprintf("VFS test: read /hello.txt to the end, %d bytes total (%s)\n",
                total, total == 40 ? "OK" : "FAIL");
        kprintf("VFS test: read after the end gives 0 (%s)\n",
                vfs_read(fd2, tmp, sizeof tmp) == 0 ? "OK" : "FAIL");
        vfs_close(fd2);
        kprintf("VFS test: read on a closed fd gives -1 (%s)\n",
                vfs_read(fd2, tmp, sizeof tmp) == -1 ? "OK" : "FAIL");
        kprintf("VFS test: closing it again gives -1 (%s)\n",
                vfs_close(fd2) == -1 ? "OK" : "FAIL");

        int fd3 = vfs_open("/docs/about.txt");
        int ok3 = fd3 >= 0 && vfs_read(fd3, tmp, 9) == 9 &&
                  memcmp(tmp, "about.txt", 9) == 0;
        vfs_close(fd3);
        kprintf("VFS test: /docs/about.txt opens and starts with \"about.txt\" (%s)\n",
                ok3 ? "OK" : "FAIL");
        kprintf("VFS test: read with a bad fd (99) gives -1 (%s)\n",
                vfs_read(99, tmp, 4) == -1 ? "OK" : "FAIL");
    } else {
        kprintf("VFS: no RAM disk to mount, skipping the file system demo.\n");
    }

    /*
     * Stretch goal: a real disk. Look for ATA drives, then try to mount
     * the data disk (drive 1 = the second hard disk) as FAT16. Done
     * before "sti" too: the disk driver polls and must not be
     * interrupted by another task. Once mounted, the disk shows up in the
     * VFS as the folder /disk, and the shell can read and write it. From
     * then on every disk access goes through the VFS disk lock.
     */
    ata_init();
    if (fat16_mount(1) != 0) {
        kprintf("FAT16: no usable data disk on drive 1.\n");
    } else {
        vfs_mount_fat16();
        kprintf("VFS: data disk mounted at /disk\n");
    }
    /* The self-test (make DISK_TEST=1) talks to fat16 directly, without the
     * disk lock. That is fine: it runs before "sti", when only this one
     * task exists, so nobody else can be using the disk. */
    fat16_selftest();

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

            /* Milestone 7 proof: after all the page tables, stacks and
             * heap blocks the tasks took, is the RAM disk unchanged? */
            if (initrd_virt)
                kprintf("RAM disk check: fingerprint now %x, at boot %x (%s)\n",
                        fingerprint(initrd_virt, initrd_size), initrd_sum_at_boot,
                        fingerprint(initrd_virt, initrd_size) == initrd_sum_at_boot
                            ? "OK, unchanged" : "CHANGED!");

            /* Milestone 8: the boot demos are over. Start the shell. It
             * is an ordinary kernel task; task 0 stays the idle task. */
            kprintf("\n");
            task_create("shell", shell_main);
        }

        __asm__ volatile ("hlt");
    }
}
