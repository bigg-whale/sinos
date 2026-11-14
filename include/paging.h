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

/* ---- Milestone 8: one address space per program ---------------------
 * A program loaded from a file gets its own page directory. Virtual
 * addresses from PROCESS_USER_START up to (not including)
 * PROCESS_USER_END are its private part; everything else is the kernel,
 * shared by every directory. A "dir" below is the PHYSICAL address of a
 * page directory (the number that goes into CR3). */
#define PROCESS_USER_START 0x40000000u   /* 1 GiB */
#define PROCESS_USER_END   0xC0000000u   /* 3 GiB */

uint32_t paging_kernel_dir(void);        /* the kernel's own directory */
uint32_t paging_current_dir(void);       /* the one in CR3 right now */
void     paging_switch_dir(uint32_t dir); /* load dir into CR3 */

/* A new directory: kernel part copied, program part empty. 0 if out of
 * memory or too many programs. */
uint32_t paging_new_dir(void);

/* Map one page in dir's private part. 0 = done, -1 = virt is outside
 * the private part, or no memory for a page table. */
int paging_map_in(uint32_t dir, uint32_t virt, uint32_t phys, uint32_t flags);

/* Like paging_get_phys, but looks in dir. */
uint32_t paging_get_phys_in(uint32_t dir, uint32_t virt);

/* Give back every frame of dir's private part, its page tables, and the
 * directory itself. dir must not be in CR3. */
void paging_free_dir(uint32_t dir);

#endif
