/*
 * heap.c: the kernel heap, with kmalloc() and kfree().
 *
 * The problem:
 *   The frame allocator hands out memory in 4 KiB pieces. Real code needs
 *   all sorts of small amounts: 20 bytes here, 300 bytes there. We need a
 *   manager that cuts big pieces into small ones, remembers who has what,
 *   and takes pieces back.
 *
 * Real-world picture: a cloakroom with one long rail. Guests hand in
 * coats of different sizes, and each coat takes a stretch of rail. When a
 * guest leaves, their stretch becomes free. A new coat goes into a free
 * stretch that is long enough. If a free stretch is much longer than the
 * coat, we use only the part we need and leave the rest free for the next
 * guest.
 *
 * The design: a chain of BLOCKS laid end to end in memory.
 *
 *   +--------+----------------+--------+------------+--------+---------+
 *   | header | your 104 bytes | header | 200 bytes  | header | free .. |
 *   +--------+----------------+--------+------------+--------+---------+
 *     block A (used)           block B (used)         block C (free)
 *
 * Every block begins with a small HEADER that says:
 *   magic: a fixed "secret" number. If it is wrong when kfree() looks,
 *          the pointer was not one of ours, or something overwrote the
 *          header. We panic rather than corrupt memory quietly.
 *   size:  how many bytes of usable space follow the header.
 *   free:  1 if nobody is using the block, 0 if it is handed out.
 *   next:  where the next block's header is (the chain).
 *
 * Why store the size in front of the block?
 *   kfree(p) is only told the ADDRESS, never the size. Like handing back
 *   a coat: the cloakroom must work out how much rail it used. So the size
 *   is written just in FRONT of the memory we return. kfree steps back one
 *   header from p and reads it.
 *
 * kmalloc, step by step:
 *   1. Round the size up to a multiple of 8. (Keeps every block aligned,
 *      so the CPU can read numbers from it quickly and safely.)
 *   2. FIRST FIT: walk the chain from the start and take the FIRST free
 *      block that is big enough. Simple and fast enough. (Best fit
 *      searches for the tightest block, which is slower.)
 *   3. SPLIT: if that block is much bigger than we need, cut it in two:
 *      the first part is ours, the rest becomes a new free block with its
 *      own header. (Otherwise one 200-byte coat would hog a 4000-byte
 *      stretch.)
 *   4. GROW: if no block fits, ask the physical memory manager for another
 *      frame, map it at the end of the heap, and try again. The heap
 *      grows upward, one page at a time, as far as we need.
 *
 * kfree, step by step:
 *   1. Step back to the header and check the magic number. A wrong magic
 *      means a bad pointer. A block already marked free means a DOUBLE
 *      FREE (freeing the same thing twice, a classic bug).
 *   2. Mark the block free.
 *   3. MERGE (coalesce) with free neighbours.
 *
 * Why merging matters: FRAGMENTATION.
 *   Imagine a car park where 10 bays are free, but every other bay holds
 *   a car. Ten bays free, yet a bus cannot park, because no two free bays
 *   touch. Memory "crumbles" the same way into many small useless free
 *   pieces. Merging joins free pieces that touch, so a free stretch
 *   becomes long again. We cannot move used blocks (the code that owns
 *   them holds their addresses), so merging is the main defence.
 */

#include <stdint.h>
#include "heap.h"
#include "pmm.h"
#include "paging.h"
#include "kprintf.h"

#define HEAP_MAGIC 0xB10C4EADu

struct block {
    uint32_t      magic;   /* always HEAP_MAGIC for a real block */
    uint32_t      size;    /* usable bytes after this header */
    uint32_t      free;    /* 1 = free, 0 = in use */
    struct block *next;    /* the block after this one, or 0 at the end */
};   /* 16 bytes: a multiple of 8, so what follows stays aligned */

#define HEADER_SIZE ((uint32_t)sizeof(struct block))
#define MIN_SPLIT   8   /* a leftover smaller than header + this is not worth keeping */

static struct block *first_block;   /* the start of the chain */
static struct block *last_block;    /* the end of the chain */
static uint32_t      heap_end;      /* first address NOT yet mapped */

/*
 * Add one more page to the end of the heap. Returns 0 if no physical
 * frame is left.
 *
 * The new page is stuck on the end of the chain. If the last block is
 * already free, it simply becomes longer. Otherwise the page becomes a
 * brand new free block (with its own header).
 */
static int grow_one_page(void)
{
    uint32_t frame = pmm_alloc_frame();
    if (frame == 0)
        return 0;

    paging_map(heap_end, frame, PAGE_WRITE);

    if (last_block && last_block->free) {
        last_block->size += 4096;
    } else {
        struct block *b = (struct block *)heap_end;
        b->magic = HEAP_MAGIC;
        b->size  = 4096 - HEADER_SIZE;
        b->free  = 1;
        b->next  = 0;
        if (last_block)
            last_block->next = b;
        else
            first_block = b;
        last_block = b;
    }

    heap_end += 4096;
    return 1;
}

void heap_init(void)
{
    heap_end    = HEAP_START;
    first_block = 0;
    last_block  = 0;

    if (!grow_one_page())
        panic("heap_init: no physical memory for the first heap page.");

    kprintf("Heap ready at %x (%u bytes free).\n",
            HEAP_START, heap_free_bytes());
}

void *kmalloc(uint32_t size)
{
    /* A request this big can never be met. Refuse it here: rounding it up
     * below would wrap round past zero and hand out a TINY block instead. */
    if (size > 0x7FFFFFFFu)
        return 0;

    /* Round up to a multiple of 8 (and never hand out 0 bytes). */
    size = (size + 7) & ~7u;
    if (size == 0)
        size = 8;

    /* First fit: take the first free block that is big enough. */
    struct block *b = first_block;
    while (b && !(b->free && b->size >= size))
        b = b->next;

    /* Nothing fits: grow page by page until the LAST block is free and
     * big enough. (New pages always join the end of the chain, so the
     * last block is the one that grows.) */
    if (!b) {
        while (!(last_block->free && last_block->size >= size)) {
            if (!grow_one_page())
                return 0;   /* physical memory has run out */
        }
        b = last_block;
    }

    /* Split: if what is left over after our part can hold a header plus
     * a little space, make it a new free block. */
    if (b->size >= size + HEADER_SIZE + MIN_SPLIT) {
        struct block *rest = (struct block *)((uint8_t *)b + HEADER_SIZE + size);
        rest->magic = HEAP_MAGIC;
        rest->size  = b->size - size - HEADER_SIZE;
        rest->free  = 1;
        rest->next  = b->next;

        b->size = size;
        b->next = rest;
        if (last_block == b)
            last_block = rest;
    }

    b->free = 0;
    /* The usable memory starts right after the header. */
    return (uint8_t *)b + HEADER_SIZE;
}

void kfree(void *ptr)
{
    if (!ptr)
        return;   /* like the real free(): freeing nothing is fine */

    uint32_t addr = (uint32_t)ptr;
    if (addr < HEAP_START + HEADER_SIZE || addr >= heap_end)
        panic("kfree: %x is not inside the heap.", addr);

    /* Step back one header to find this block's notes. */
    struct block *b = (struct block *)(addr - HEADER_SIZE);

    if (b->magic != HEAP_MAGIC)
        panic("kfree: bad pointer %x (header magic is %x, expected %x).",
              addr, b->magic, HEAP_MAGIC);
    if (b->free)
        panic("kfree: double free of %x.", addr);

    b->free = 1;

    /*
     * Merge: walk the whole chain and glue every free block to the free
     * block after it. Blocks sit end to end, so "next" always touches.
     * The swallowed header is wiped (magic = 0), so a stale pointer to
     * it fails the magic check instead of looking valid.
     * (A faster heap would only look at the neighbours of b. A whole walk
     * is simpler, and clearly correct.)
     */
    for (struct block *cur = first_block; cur; cur = cur->next) {
        while (cur->free && cur->next && cur->next->free) {
            struct block *gone = cur->next;
            cur->size += HEADER_SIZE + gone->size;
            cur->next  = gone->next;
            if (last_block == gone)
                last_block = cur;
            gone->magic = 0;
        }
    }
}

uint32_t heap_used_bytes(void)
{
    uint32_t total = 0;
    for (struct block *b = first_block; b; b = b->next)
        if (!b->free)
            total += b->size;
    return total;
}

uint32_t heap_free_bytes(void)
{
    uint32_t total = 0;
    for (struct block *b = first_block; b; b = b->next)
        if (b->free)
            total += b->size;
    return total;
}
