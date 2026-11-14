/*
 * pmm.h: the physical memory manager.
 *
 * It keeps track of every 4 KiB chunk of real RAM (called a FRAME) and
 * knows which ones are free. Anyone who needs memory asks it for a frame.
 *
 * Addresses in this file are PHYSICAL addresses: real positions in the
 * RAM chips.
 */

#ifndef SINOS_PMM_H
#define SINOS_PMM_H

#include <stdint.h>
#include "multiboot.h"

#define FRAME_SIZE 4096

/* Read GRUB's memory map and work out which frames are free. */
void pmm_init(struct multiboot_info *mbi);

/* Hand out one free frame: returns its physical address, always a
 * multiple of 4096. Returns the LOWEST free frame. Returns 0 if memory
 * has run out (frame 0 is never free, so 0 can never be a real answer). */
uint32_t pmm_alloc_frame(void);

/* Give a frame back. "addr" must be an address pmm_alloc_frame() gave. */
void pmm_free_frame(uint32_t addr);

uint32_t pmm_free_frames(void);    /* how many frames are free right now */
uint32_t pmm_total_frames(void);   /* how many frames the machine has */

/* Is the frame holding this address free (could be handed out)? 1 = yes.
 * Used by self-tests to prove a frame is protected. */
int pmm_frame_is_free(uint32_t addr);

#endif
