/*
 * paging.c: virtual memory, with page tables.
 *
 * Real-world picture: a hotel keycard. Your card says "room 5". The front
 * desk decides which REAL room that is. Another guest also has a card that
 * says "room 5", and the desk sends them to a different real room. Same
 * number on the card, different room behind the door. And you cannot
 * open the other guest's room, because no number on YOUR card leads there.
 *
 * Translate the picture:
 *   card number          = virtual address (what a program uses)
 *   real room            = physical address (a place in the RAM chips)
 *   the front desk       = the CPU's paging hardware (the MMU)
 *   the desk's ledger    = the page tables, which the KERNEL writes
 *
 * Words:
 *   PAGE  = a 4 KiB chunk of VIRTUAL addresses (a "room number" range).
 *   FRAME = a 4 KiB chunk of PHYSICAL memory (a real room). Frames are
 *           handed out by pmm.c. A page is "mapped" when the ledger says
 *           which frame it leads to.
 *
 * Why a ledger with two levels?
 *   One flat list with an entry for each of the 1,048,576 pages would be
 *   4 MiB per list. Too much to keep for every program. So x86 uses a
 *   book with two levels, like a library: first a floor directory, then
 *   the shelf, then the book.
 *
 *     PAGE DIRECTORY: 1024 entries. Each one points at a page table.
 *     PAGE TABLE:     1024 entries. Each one points at one frame.
 *
 *   Both are exactly 4 KiB (1024 entries x 4 bytes). Tables nobody uses
 *   do not have to exist at all: their directory entry is just empty.
 *
 * How a 32-bit virtual address is split (10 + 10 + 12 bits):
 *
 *     31          22 21          12 11            0
 *     +-------------+--------------+---------------+
 *     | directory   |  table       |  offset       |
 *     | index (10)  |  index (10)  |  (12)         |
 *     +-------------+--------------+---------------+
 *
 *   - top 10 bits: which entry of the directory (1024 choices)
 *   - next 10 bits: which entry of that page table (1024 choices)
 *   - low 12 bits: which byte inside the 4 KiB frame (4096 choices)
 *
 *   The CPU takes the frame's address from the table entry and adds the
 *   offset. The offset passes through untouched, which is why pages and
 *   frames are exactly the same size.
 *
 * The three special registers:
 *   CR3 = "the directory is HERE". Holds the physical address of the page
 *         directory. (The front desk's ledger is on this shelf.)
 *   CR0 = a row of control switches. Bit 31 is "PG": 0 = paging off, every
 *         address is physical; 1 = paging on, every address goes through
 *         the tables. (The moment the front desk opens for business.)
 *   CR2 = after a page fault, holds the virtual address that was being
 *         touched. (The room number the guest asked for.)
 *
 * Why IDENTITY-map first?
 *   "Identity mapping" means virtual address = physical address: card
 *   "room 5" leads to real room 5. The kernel is running RIGHT NOW at
 *   addresses like 0x100000, and its stack, its code and the screen at
 *   0xB8000 are all at those places. The instant we set the PG bit, the
 *   very next instruction fetch goes through the tables. If those
 *   addresses did not map to themselves, the CPU would look for the next
 *   instruction in the wrong place (or nowhere) and fault. Identity
 *   mapping makes turning paging on invisible: everything stays where it
 *   was. After that we can add NEW mappings (like the heap) at will.
 *
 * Why is page 0 left unmapped?
 *   In C a NULL pointer is address 0. If address 0 is not mapped, using a
 *   NULL pointer causes a page fault right away instead of silently
 *   reading garbage. A loud bug is a better bug.
 */

#include <stdint.h>
#include "paging.h"
#include "pmm.h"
#include "idt.h"
#include "kprintf.h"
#include "string.h"

/* How much memory we identity-map: 16 MiB = 4 page tables, because each
 * table covers 1024 pages x 4 KiB = 4 MiB. */
#define IDENTITY_BYTES  PAGING_IDENTITY_BYTES
#define IDENTITY_TABLES (IDENTITY_BYTES / (4u * 1024u * 1024u))

/*
 * The directory and the first tables are ordinary static arrays in the
 * kernel's memory. "aligned(4096)" matters: the CPU wants every table to
 * start at a multiple of 4096, because the low 12 bits of the address in
 * CR3 and in each entry are used for flag bits instead of the address.
 *
 * They sit inside the kernel image, so pmm.c already counts these frames
 * as used.
 */
static uint32_t page_directory[1024] __attribute__((aligned(4096)));
static uint32_t page_tables[IDENTITY_TABLES][1024]
    __attribute__((aligned(4096)));

/* Lets the CPU know that the ledger entry for ONE page changed. The CPU
 * keeps a small notebook of recent look-ups (the TLB) to be fast, and the
 * notebook could still hold the old answer. "invlpg" tears out that one
 * page of the notebook. */
static void flush_page(uint32_t virt)
{
    __asm__ volatile ("invlpg (%0)" : : "r"(virt) : "memory");
}

/*
 * Exception 14. The CPU calls this when a page look-up fails. It pushed
 * an ERROR CODE whose low three bits say why:
 *   bit 0: 0 = the page was not present (no mapping at all)
 *          1 = the page was there but the access broke a rule (protection)
 *   bit 1: 0 = the code was reading, 1 = it was writing
 *   bit 2: 0 = it happened in kernel mode, 1 = in user mode
 * And register CR2 holds the virtual address that was touched.
 *
 * A page fault is not always a bug. Real operating systems use it on
 * purpose: for example to load a page back from disk (the Windows
 * pagefile). For now SinOS has no such tricks, so every fault is fatal and
 * we just explain it as clearly as we can.
 */
static void page_fault_handler(struct registers *r)
{
    uint32_t address;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(address));

    uint32_t e = r->err_code;

    panic("CPU exception 14: Page fault\n"
          "  The code touched address %x\n"
          "  That was a %s, in %s mode, and %s\n"
          "  The instruction that did it is at address %x\n"
          "  (error code %x)",
          address,
          (e & 2) ? "WRITE" : "READ",
          (e & 4) ? "user" : "kernel",
          (e & 1) ? "the page was present (a protection rule was broken)"
                  : "the page was NOT present (nothing is mapped there)",
          r->eip, e);
}

void paging_init(void)
{
    /* Install our handler first, so a mistake in the next lines gives a
     * readable message instead of a silent reboot. */
    isr_install_handler(14, page_fault_handler);

    /* Fill the page tables: virtual address = physical address. Table t,
     * entry i covers page number t*1024 + i, whose address is that number
     * times 4096. The entry holds that address plus flag bits in its low
     * 12 bits: present + writable. */
    for (uint32_t t = 0; t < IDENTITY_TABLES; t++) {
        for (uint32_t i = 0; i < 1024; i++) {
            uint32_t page_number = t * 1024 + i;
            page_tables[t][i] = (page_number * 4096) | PAGE_PRESENT | PAGE_WRITE;
        }
    }

    /* Page 0 stays empty (all zeros = not present), so that a NULL
     * pointer faults instead of working. */
    page_tables[0][0] = 0;

    /* The directory: its first 4 entries point at our 4 tables. The rest
     * stay empty. static arrays start as all zeros, so "not present". */
    for (uint32_t t = 0; t < IDENTITY_TABLES; t++)
        page_directory[t] = (uint32_t)&page_tables[t] | PAGE_PRESENT | PAGE_WRITE;

    /* CR3 <- "the directory is here". The directory is identity-mapped,
     * so its virtual and physical address are the same number. */
    __asm__ volatile ("mov %0, %%cr3" : : "r"((uint32_t)page_directory)
                      : "memory");

    /* CR0: read it, switch on bit 31 (PG), write it back. From the next
     * instruction on, every address goes through the tables. Our code is
     * identity-mapped, so the next instruction is found right where it
     * always was. */
    uint32_t cr0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 |= 0x80000000u;
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0) : "memory");

    kprintf("Paging on: first %u MiB identity-mapped, page 0 left unmapped.\n",
            IDENTITY_BYTES / (1024 * 1024));
}

/*
 * ---------------------------------------------------------------------
 * Milestone 8: one address space per program ("process").
 *
 * Real-world picture: every hotel guest gets their OWN ledger page for
 * the guest floors, but the staff floors (the kernel) are printed the
 * same in every ledger. Guest A's "room 5" and guest B's "room 5" are
 * different real rooms, and neither can even name the other's room.
 *
 * In SinOS terms:
 *   - The KERNEL directory is page_directory above. Kernel tasks (and the
 *     small Milestone 6 ring-3 tests) use it.
 *   - Every program loaded from a file gets its own directory (one frame).
 *     Entries for virtual addresses PROCESS_USER_START .. PROCESS_USER_END
 *     (1 GiB .. 3 GiB) belong to that program alone. All the OTHER entries
 *     are copies of the kernel directory's entries, so they point at the
 *     very same page tables: the kernel looks the same from every program.
 *   - Switching program = loading a different directory into CR3. The
 *     scheduler does that (task.c).
 *
 * The catch: if the kernel later needs a NEW page table outside the
 * program part (say the heap grows past 4 MiB), every program directory
 * must get the new entry too, or the kernel would vanish from view while
 * that program runs. So we keep a list of all program directories and
 * copy such changes into each of them (kernel_pde_changed below).
 * ---------------------------------------------------------------------
 */

#define USER_PDE_FIRST (PROCESS_USER_START >> 22)   /* entry 256 */
#define USER_PDE_END   (PROCESS_USER_END >> 22)     /* entry 768 (not included) */

/* Most program directories that can exist at once. */
#define MAX_PROCESS_DIRS 32
static uint32_t process_dirs[MAX_PROCESS_DIRS];   /* 0 = free slot */

static int is_user_pde(uint32_t dir_index)
{
    return dir_index >= USER_PDE_FIRST && dir_index < USER_PDE_END;
}

/* Directory entry dir_index of the KERNEL directory changed. If it is a
 * kernel-part entry, copy it into every program directory. */
static void kernel_pde_changed(uint32_t dir_index)
{
    if (is_user_pde(dir_index))
        return;
    for (int i = 0; i < MAX_PROCESS_DIRS; i++)
        if (process_dirs[i])
            ((uint32_t *)process_dirs[i])[dir_index] = page_directory[dir_index];
}

static uint32_t read_cr3(void)
{
    uint32_t v;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(v));
    return v & 0xFFFFF000u;
}

/*
 * Get a new, zeroed page-table frame. All our tables and directories are
 * written through their PHYSICAL address, so they must lie inside the
 * identity-mapped first 16 MiB (see the KNOWN LIMITATION in map_in).
 * Returns 0 if there is no suitable frame.
 */
static uint32_t new_table_frame(void)
{
    uint32_t f = pmm_alloc_frame();
    if (f == 0)
        return 0;
    if (f >= IDENTITY_BYTES) {
        pmm_free_frame(f);
        return 0;
    }
    memset((void *)f, 0, 4096);
    return f;
}

/*
 * The real work of "map virt to phys" in ANY directory. Returns 0, or -1
 * if a page table was needed and there was no memory for it.
 *
 * KNOWN LIMITATION: we write to page tables using their PHYSICAL address
 * as if it were virtual. That only works because the PMM hands out the
 * LOWEST free frames, and those sit inside the first 16 MiB that we
 * identity-mapped. A grown-up kernel would map each new table somewhere
 * first. new_table_frame() refuses frames above 16 MiB, so the problem
 * shows up as "out of memory" instead of a mysterious crash.
 */
static int map_in(uint32_t *dir, uint32_t virt, uint32_t phys, uint32_t flags)
{
    uint32_t dir_index   = virt >> 22;            /* top 10 bits */
    uint32_t table_index = (virt >> 12) & 0x3FF;  /* middle 10 bits */
    int dir_changed = 0;

    if (!(dir[dir_index] & PAGE_PRESENT)) {
        /* This 4 MiB part of the address space has no page table yet. */
        uint32_t table_phys = new_table_frame();
        if (table_phys == 0)
            return -1;
        dir[dir_index] = table_phys | PAGE_PRESENT | PAGE_WRITE;
        dir_changed = 1;
    }

    /* The CPU checks the "user" switch at BOTH levels: a ring-3 program
     * may use a page only if the directory entry AND the table entry say
     * so. So a user page needs the switch on in the directory too. The
     * other pages of that table stay kernel-only through their own
     * entries. */
    if ((flags & PAGE_USER) && !(dir[dir_index] & PAGE_USER)) {
        dir[dir_index] |= PAGE_USER;
        dir_changed = 1;
    }

    /* The directory entry holds the table's address in its top 20 bits;
     * mask off the flags to get it back. */
    uint32_t *table = (uint32_t *)(dir[dir_index] & 0xFFFFF000u);
    table[table_index] = (phys & 0xFFFFF000u) | flags | PAGE_PRESENT;

    if (dir_changed && dir == page_directory)
        kernel_pde_changed(dir_index);

    /* Tear the old answer out of the TLB notebook. A kernel-part page is
     * shared by EVERY directory, so this is needed even when dir is not
     * the one in CR3 right now. For any other page it is harmless. */
    flush_page(virt);
    return 0;
}

/* Which table entry does virt use in dir? 0 if there is no table. */
static uint32_t *entry_in(uint32_t *dir, uint32_t virt)
{
    uint32_t dir_entry = dir[virt >> 22];
    if (!(dir_entry & PAGE_PRESENT))
        return 0;
    uint32_t *table = (uint32_t *)(dir_entry & 0xFFFFF000u);
    return &table[(virt >> 12) & 0x3FF];
}

void paging_map(uint32_t virt, uint32_t phys, uint32_t flags)
{
    if (map_in(page_directory, virt, phys, flags) != 0)
        panic("paging_map: no memory (below 16 MiB) for a page table "
              "to map %x.", virt);
}

void paging_unmap(uint32_t virt)
{
    uint32_t *e = entry_in(page_directory, virt);
    if (!e)
        return;   /* no table at all, so nothing is mapped here */
    *e = 0;
    flush_page(virt);
}

uint32_t paging_get_phys(uint32_t virt)
{
    return paging_get_phys_in((uint32_t)page_directory, virt);
}

uint32_t paging_get_phys_in(uint32_t dir, uint32_t virt)
{
    uint32_t *e = entry_in((uint32_t *)dir, virt);
    if (!e || !(*e & PAGE_PRESENT))
        return 0;

    /* Frame address from the entry, plus the offset from the virtual
     * address: exactly what the CPU does in hardware. */
    return (*e & 0xFFFFF000u) | (virt & 0xFFFu);
}

void paging_make_user(uint32_t start, uint32_t end)
{
    for (uint32_t virt = start & 0xFFFFF000u; virt < end; virt += 4096) {
        uint32_t *e = entry_in(page_directory, virt);
        if (!e || !(*e & PAGE_PRESENT))
            panic("paging_make_user: %x is not mapped.", virt);

        page_directory[virt >> 22] |= PAGE_USER;
        kernel_pde_changed(virt >> 22);
        *e |= PAGE_USER;
        flush_page(virt);
    }
}

int paging_user_ok(uint32_t addr, uint32_t len)
{
    if (len == 0)
        return 1;

    uint32_t last = addr + len - 1;
    if (last < addr)
        return 0;       /* the range wraps round the top of memory */

    /* Check in the address space that is active RIGHT NOW (the calling
     * program's own directory, from CR3), the same way the CPU would
     * check it for a ring-3 program: "user" switch on at both levels. */
    uint32_t *dir = (uint32_t *)read_cr3();

    for (uint32_t page = addr >> 12; page <= (last >> 12); page++) {
        uint32_t dir_entry = dir[page >> 10];
        if ((dir_entry & (PAGE_PRESENT | PAGE_USER)) != (PAGE_PRESENT | PAGE_USER))
            return 0;

        uint32_t *table = (uint32_t *)(dir_entry & 0xFFFFF000u);
        uint32_t entry = table[page & 0x3FF];
        if ((entry & (PAGE_PRESENT | PAGE_USER)) != (PAGE_PRESENT | PAGE_USER))
            return 0;

        if (page == 0xFFFFF)
            break;      /* the very last page: page++ would wrap to 0 */
    }
    return 1;
}

uint32_t paging_kernel_dir(void)
{
    return (uint32_t)page_directory;   /* identity-mapped: virtual = physical */
}

uint32_t paging_current_dir(void)
{
    return read_cr3();
}

void paging_switch_dir(uint32_t dir)
{
    /* Writing CR3 also empties the whole TLB notebook, which makes the
     * next memory accesses slower, so skip it if nothing changes. */
    if (dir != read_cr3())
        __asm__ volatile ("mov %0, %%cr3" : : "r"(dir) : "memory");
}

uint32_t paging_new_dir(void)
{
    uint32_t flags;
    __asm__ volatile ("pushf; pop %0; cli" : "=r"(flags));

    uint32_t result = 0;
    int slot = -1;
    for (int i = 0; i < MAX_PROCESS_DIRS; i++)
        if (process_dirs[i] == 0) {
            slot = i;
            break;
        }

    if (slot >= 0) {
        uint32_t dir = new_table_frame();     /* already all zeros */
        if (dir) {
            /* Kernel part: same entries (same tables) as the kernel's. The
             * program part (entries 256 .. 767) stays empty. */
            uint32_t *d = (uint32_t *)dir;
            for (uint32_t i = 0; i < 1024; i++)
                if (!is_user_pde(i))
                    d[i] = page_directory[i];
            process_dirs[slot] = dir;
            result = dir;
        }
    }

    __asm__ volatile ("push %0; popf" : : "r"(flags) : "cc");
    return result;
}

int paging_map_in(uint32_t dir, uint32_t virt, uint32_t phys, uint32_t flags)
{
    /* Programs may only get pages in their own part of the address
     * space. A page anywhere else would land in a page table SHARED with
     * the kernel and every other program. */
    if (virt < PROCESS_USER_START || virt >= PROCESS_USER_END)
        return -1;
    return map_in((uint32_t *)dir, virt, phys, flags);
}

void paging_free_dir(uint32_t dir)
{
    if (dir == 0 || dir == (uint32_t)page_directory)
        return;
    if (dir == read_cr3())
        panic("paging_free_dir: the directory %x is still in use (CR3).", dir);

    uint32_t flags;
    __asm__ volatile ("pushf; pop %0; cli" : "=r"(flags));

    uint32_t *d = (uint32_t *)dir;
    /* Only the program part belongs to this directory. The kernel part
     * points at shared tables: never free those. */
    for (uint32_t i = USER_PDE_FIRST; i < USER_PDE_END; i++) {
        if (!(d[i] & PAGE_PRESENT))
            continue;
        uint32_t *table = (uint32_t *)(d[i] & 0xFFFFF000u);
        for (uint32_t j = 0; j < 1024; j++)
            if (table[j] & PAGE_PRESENT)
                pmm_free_frame(table[j] & 0xFFFFF000u);   /* the program's page */
        pmm_free_frame((uint32_t)table);                  /* the table itself */
    }

    for (int i = 0; i < MAX_PROCESS_DIRS; i++)
        if (process_dirs[i] == dir)
            process_dirs[i] = 0;
    pmm_free_frame(dir);

    __asm__ volatile ("push %0; popf" : : "r"(flags) : "cc");
}
