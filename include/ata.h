/*
 * ata.h: the hard disk driver's interface (SinOS's "black box").
 *
 * Talks to the primary IDE bus (the classic PC disk cable) using PIO:
 * the CPU itself copies every byte, one 16-bit word at a time. No
 * interrupts, no DMA. Slow but simple, and plenty for a hobby OS.
 *
 * Drives are picked by number: 0 = primary master, 1 = primary slave.
 * A disk is read and written in "sectors" of 512 bytes. Think of the
 * disk as a long numbered row of mailboxes: you ask for box number 'lba'
 * (the sector number, counting from 0) and how many boxes in a row.
 */

#ifndef SINOS_ATA_H
#define SINOS_ATA_H

#include <stdint.h>

#define ATA_SECTOR_SIZE 512

/* Look for drives 0 and 1 (IDENTIFY) and print what was found. */
void ata_init(void);

/* How many sectors the drive has. 0 if the drive is not there. */
uint32_t ata_drive_sectors(int drive);

/* Read 'count' sectors starting at sector 'lba' into buf.
 * buf must hold count * 512 bytes. Returns 0 = ok, negative = error. */
int ata_read_sectors(int drive, uint32_t lba, uint32_t count, void *buf);

/* Write 'count' sectors from buf, then flush the drive's cache.
 * Returns 0 = ok, negative = error. */
int ata_write_sectors(int drive, uint32_t lba, uint32_t count, const void *buf);

#endif
