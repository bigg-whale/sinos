/*
 * pmm.c: the physical memory manager (PMM).
 *
 * The problem:
 *   The kernel needs to hand out memory: for page tables, for the heap,
 *   later for programs. To do that it must know which parts of the RAM are
 *   free and which are already taken. And it cannot just guess: parts of
 *   the address space are not RAM at all (the screen, the BIOS, hardware).
 *
 * The idea:
 *   Cut all of memory into 4 KiB pieces called FRAMES. Frame 0 is bytes
 *   0 to 4095, frame 1 is bytes 4096 to 8191, and so on. To find the frame
 *   that holds an address, divide by 4096 (the same as shifting right by
 *   12 bits). Then keep one yes/no note per frame: "is it free?".
 *
 * Real-world picture: a car park with numbered bays, and a board at the
 * entrance with one light per bay. Green = empty, red = taken. Finding a
 * free bay means looking along the board until you see a green light.
 * Ours is a board with 1 bit per frame: 0 = free, 1 = used.
 *
 * How big is the board?
 *   A 32-bit address can name 4 GiB of memory. 4 GiB / 4 KiB = 1,048,576
 *   frames. One bit each = 1,048,576 bits = 128 KiB. That is small enough
 *   to keep as a plain static array, even when the machine has less RAM
 *   (QEMU gives us 128 MB). The array is called a BITMAP.
 *
 * Steps in pmm_init():
 *   1. Mark EVERY frame used. (Safe default: if we know nothing about a
 *      frame, we must not hand it out.)
 *   2. Read GRUB's memory map and mark the frames of "available" regions
 *      as free.
 *   3. Mark some of those used again, because they are in use right now:
 *      everything below 1 MiB, our own kernel, GRUB's report, and the
 *      modules GRUB loaded (the RAM disk).
 */

#include <stdint.h>
#include "pmm.h"
#include "multiboot.h"
#include "kprintf.h"

/* Defined by linker.ld: the first address of the kernel and the first
 * address after it. We only ever use their ADDRESSES, never read them,
 * so they are declared as single bytes. */
extern char kernel_start[];
extern char kernel_end[];

#define MAX_FRAMES  1048576            /* 4 GiB / 4 KiB */
#define ONE_MIB     0x100000u

/* The board of lights: 1048576 bits packed into 32768 words of 32 bits.
 * Bit number f is frame f: word f / 32, bit f % 32. */
static uint32_t bitmap[MAX_FRAMES / 32];

static uint32_t total_frames;   /* frames of real, usable RAM found */
static uint32_t free_frames;    /* how many of those are free right now */

/* ---- tiny bit helpers ---------------------------------------------- */

static int frame_is_used(uint32_t frame)
{
    return (bitmap[frame / 32] >> (frame % 32)) & 1;
}

/* Switch frame f to "used". Keeps the free counter honest. */
static void mark_used(uint32_t frame)
{
    if (!frame_is_used(frame)) {
        bitmap[frame / 32] |= (1u << (frame % 32));
        free_frames--;
    }
}

static void mark_free(uint32_t frame)
{
    if (frame_is_used(frame)) {
        bitmap[frame / 32] &= ~(1u << (frame % 32));
        free_frames++;
    }
}

/*
 * Mark every frame touched by the byte range [start, end) as used.
 * "Touched" means even partly: if the range starts in the middle of a
 * frame, the whole frame is taken, so we round the start DOWN and the end
 * UP. Like a parking bay: if your car sticks out into the next bay, you
 * are using both.
 */
static void mark_range_used(uint32_t start, uint32_t end)
{
    uint32_t first = start / FRAME_SIZE;
    uint32_t last  = (end + FRAME_SIZE - 1) / FRAME_SIZE;   /* round up */

    for (uint32_t f = first; f < last && f < MAX_FRAMES; f++)
        mark_used(f);
}

/* ---- the public functions ------------------------------------------ */

void pmm_init(struct multiboot_info *mbi)
{
    /* Step 1: everything used. 0xFFFFFFFF = 32 bits all set. */
    for (uint32_t i = 0; i < MAX_FRAMES / 32; i++)
        bitmap[i] = 0xFFFFFFFFu;
    free_frames = 0;
    total_frames = 0;

    if (!(mbi->flags & MULTIBOOT_FLAG_MMAP))
        panic("GRUB did not give us a memory map (flags = %x).", mbi->flags);

    /* Step 2: walk the memory map. Each entry says "from base, length
     * bytes, of this type". We print them all, so the log shows what the
     * machine really looks like. */
    kprintf("Memory map from GRUB:\n");

    uint32_t entry_addr = mbi->mmap_addr;
    uint32_t map_end    = mbi->mmap_addr + mbi->mmap_length;

    while (entry_addr < map_end) {
        struct multiboot_mmap_entry *e =
            (struct multiboot_mmap_entry *)entry_addr;

        int usable = (e->type == MULTIBOOT_MEMORY_AVAILABLE);

        /* kprintf can only print 32-bit numbers. A region above 4 GiB
         * cannot be used by a 32-bit kernel anyway, so we say so and skip
         * it. A length longer than 4 GiB is shown as 0xFFFFFFFF. */
        if (e->base >= 0x100000000ull) {
            kprintf("  above 4 GiB, ignored (%s)\n",
                    usable ? "usable" : "reserved");
        } else {
            uint64_t end64 = e->base + e->length;
            uint32_t len32 = e->length >= 0x100000000ull
                                 ? 0xFFFFFFFFu : (uint32_t)e->length;
            kprintf("  base %x  length %x  %s\n",
                    (uint32_t)e->base, len32,
                    usable ? "usable" : "reserved");

            if (usable) {
                /* Clamp the end to 4 GiB. Then only whole frames count:
                 * round the start UP and the end DOWN, because a frame
                 * that is only half inside the region is not fully ours. */
                if (end64 > 0x100000000ull)
                    end64 = 0x100000000ull;
                uint32_t first = (uint32_t)((e->base + FRAME_SIZE - 1)
                                            / FRAME_SIZE);
                uint32_t last  = (uint32_t)(end64 / FRAME_SIZE);
                for (uint32_t f = first; f < last; f++) {
                    bitmap[f / 32] &= ~(1u << (f % 32));   /* free */
                    free_frames++;
                    total_frames++;
                }
            }
        }

        /* The entry's own "size" field does not count itself (4 bytes),
         * so the next entry begins size + 4 bytes further on. */
        entry_addr += e->size + 4;
    }

    /* Step 3: take back what is in use right now. */

    /* Everything below 1 MiB: the BIOS, the screen at 0xB8000, GRUB's
     * leftovers. Old PC hardware lives here, so we never hand it out. */
    mark_range_used(0, ONE_MIB);

    /* Our own kernel: code, data, stack and the arrays. */
    mark_range_used((uint32_t)kernel_start, (uint32_t)kernel_end);

    /* GRUB's report and its memory map. They sit somewhere in RAM that
     * the map calls free, so they have to be protected too (we read them
     * above, but a later user of that frame would overwrite them). */
    mark_range_used((uint32_t)mbi, (uint32_t)mbi + sizeof(*mbi));
    mark_range_used(mbi->mmap_addr, mbi->mmap_addr + mbi->mmap_length);

    /*
     * Milestone 7: GRUB's modules (the RAM disk, "initrd"). GRUB copied
     * them into RAM that the memory map calls FREE. If we do not take
     * those frames out of the pool, pmm_alloc_frame() will one day hand
     * them out, and the next page table, stack or heap page would
     * silently overwrite the files. Nothing would crash at that moment:
     * the files would just turn into garbage later. So we protect:
     *   - the list of module entries,
     *   - each module's own bytes,
     *   - each module's name text.
     * (The list lives in the mbi area GRUB filled in; we never trust the
     * numbers blindly: no module, or a huge count, is simply ignored.)
     */
    if ((mbi->flags & MULTIBOOT_FLAG_MODS) && mbi->mods_count > 0 &&
        mbi->mods_count <= 16) {
        struct multiboot_module *mods =
            (struct multiboot_module *)mbi->mods_addr;

        mark_range_used(mbi->mods_addr,
                        mbi->mods_addr + mbi->mods_count * (uint32_t)sizeof(*mods));
        for (uint32_t i = 0; i < mbi->mods_count; i++) {
            if (mods[i].mod_end > mods[i].mod_start)
                mark_range_used(mods[i].mod_start, mods[i].mod_end);
            if (mods[i].string)
                mark_range_used(mods[i].string, mods[i].string + 64);
        }
    }

    kprintf("Physical memory: %u frames free of %u (%u MiB free)\n",
            free_frames, total_frames,
            free_frames * FRAME_SIZE / ONE_MIB);
}

/*
 * Find the lowest free frame. We look at the board one word (32 lights)
 * at a time: a word of 0xFFFFFFFF means "all 32 taken", so we skip it in
 * one step instead of checking 32 bits. When a word has a zero bit, the
 * lowest zero bit is the answer.
 *
 * Why the LOWEST? Low frames are the ones inside the part of memory we
 * map one-to-one (see paging.c), so the kernel can always touch them.
 */
uint32_t pmm_alloc_frame(void)
{
    for (uint32_t w = 0; w < MAX_FRAMES / 32; w++) {
        if (bitmap[w] == 0xFFFFFFFFu)
            continue;

        for (uint32_t bit = 0; bit < 32; bit++) {
            if (!((bitmap[w] >> bit) & 1)) {
                uint32_t frame = w * 32 + bit;
                mark_used(frame);
                return frame * FRAME_SIZE;
            }
        }
    }
    return 0;   /* nothing free: out of memory */
}

void pmm_free_frame(uint32_t addr)
{
    uint32_t frame = addr / FRAME_SIZE;

    /* Catch silly mistakes loudly: a bad address, or freeing a frame that
     * is already free (a "double free"). Both mean a bug in the kernel. */
    if (addr % FRAME_SIZE != 0 || frame >= MAX_FRAMES)
        panic("pmm_free_frame: bad address %x", addr);
    if (!frame_is_used(frame))
        panic("pmm_free_frame: frame %x is already free (double free)", addr);

    mark_free(frame);
}

uint32_t pmm_free_frames(void)
{
    return free_frames;
}

uint32_t pmm_total_frames(void)
{
    return total_frames;
}

int pmm_frame_is_free(uint32_t addr)
{
    uint32_t frame = addr / FRAME_SIZE;
    if (frame >= MAX_FRAMES)
        return 0;
    return !frame_is_used(frame);
}
