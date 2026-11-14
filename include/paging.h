/*
 * paging.h: virtual memory. See paging.c for the full explanation.
 *
 * Short version: with paging on, every address the CPU uses is VIRTUAL.
 * The CPU looks it up in tables the kernel writes, and the tables say
 * which real (PHYSICAL) frame of RAM it means.
 */

#ifndef SINOS_PAGING_H
#define SINOS_PAGING_H

#include <stdint.h>

/* Flag bits that live in the low 12 bits of a page table entry. */
#define PAGE_PRESENT 0x1   /* the entry is valid: this page is mapped */
#define PAGE_WRITE   0x2   /* writing is allowed (otherwise read-only) */
#define PAGE_USER    0x4   /* programs (not just the kernel) may use it */

/* How much memory is identity-mapped (virtual = physical) right after
 * paging_init(). Anything above this is NOT reachable until you map it. */
#define PAGING_IDENTITY_BYTES (16u * 1024u * 1024u)

/* Build the tables, identity-map the first 16 MiB, switch paging on, and
 * install the page fault handler. */
void paging_init(void);

/* "From now on, virtual address virt means physical address phys."
 * Both should be multiples of 4096. flags is PAGE_WRITE, PAGE_USER, ...
 * (PAGE_PRESENT is added for you). */
void paging_map(uint32_t virt, uint32_t phys, uint32_t flags);

/* Remove the mapping for virt, so touching it causes a page fault. */
void paging_unmap(uint32_t virt);

/* Which physical address does virt lead to? 0 if it is not mapped. */
uint32_t paging_get_phys(uint32_t virt);

/* Open the already-mapped pages from start up to end to ring-3 programs
 * (adds PAGE_USER). Used for the area that holds the user programs. */
void paging_make_user(uint32_t start, uint32_t end);

/* May a ring-3 program use every byte from addr to addr + len? 1 = yes.
 * System calls use this to check pointers that programs hand in. */
int paging_user_ok(uint32_t addr, uint32_t len);

#endif
