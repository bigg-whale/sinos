/*
 * heap.h: the kernel heap, our own malloc and free.
 *
 * kmalloc(n) gives you n bytes of memory to use, of any size you like.
 * kfree(p) gives them back when you are finished. (Page frames only come
 * in 4 KiB pieces. The heap cuts those big pieces into the small ones
 * that real code wants, like a struct of 20 bytes.)
 */

#ifndef SINOS_HEAP_H
#define SINOS_HEAP_H

#include <stdint.h>

/* Where the heap begins in virtual memory, far from everything else. */
#define HEAP_START 0xD0000000u

/* Set up the heap with its first page. */
void heap_init(void);

/* Get at least "size" usable bytes (rounded up to a multiple of 8).
 * Returns 0 only if physical memory has run out. */
void *kmalloc(uint32_t size);

/* Give a block back. kfree(0) is allowed and does nothing. Passing an
 * address that kmalloc did not give out, or freeing twice, panics. */
void kfree(void *ptr);

/* Bytes currently handed out / currently available inside the heap.
 * These count usable bytes only, not the small headers in between. */
uint32_t heap_used_bytes(void);
uint32_t heap_free_bytes(void);

#endif
