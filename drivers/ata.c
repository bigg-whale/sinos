/*
 * ata.c: the hard disk driver (primary IDE bus, PIO, LBA28, polling).
 *
 * How we talk to a disk:
 *   The disk has a little row of "mailbox" ports (0x1F0..0x1F7). To read
 *   sectors we write down WHICH sector (the LBA number) and HOW MANY,
 *   then post a command byte. Then we wait, asking "are you ready?" until
 *   the status port says the data is ready (DRQ). Then we copy 256 words
 *   (= 512 bytes) out of the data port. Like ordering at a counter: you
 *   say what you want, you wait, you take the tray.
 *
 * Polling and timeouts:
 *   We never use interrupts here (we switch them off with nIEN in the
 *   control register). Every waiting loop has a limit, so a missing or
 *   broken disk can never freeze the kernel. We just return an error.
 *
 * LBA28:
 *   The sector number has 28 bits, so at most 2^28 sectors = 128 GiB.
 *   That is far more than we need.
 *
 * Drives: 0 = primary master, 1 = primary slave. Either may be missing.
 * (On a CD-ROM boot there may be only a slave.)
 */

#include <stdint.h>
#include <stddef.h>
#include "ata.h"
#include "io.h"
#include "kprintf.h"

/* ---- 16-bit port helpers (io.h only has the byte ones) ---- */

static inline uint16_t inw(uint16_t port)
{
    uint16_t value;
    __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outw(uint16_t port, uint16_t value)
{
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

/* ---- ports ---- */

#define ATA_IO_BASE   0x1F0
#define ATA_CTRL_BASE 0x3F6

#define REG_DATA      (ATA_IO_BASE + 0)  /* 16-bit data window */
#define REG_ERROR     (ATA_IO_BASE + 1)
#define REG_SECCOUNT  (ATA_IO_BASE + 2)
#define REG_LBA_LOW   (ATA_IO_BASE + 3)
#define REG_LBA_MID   (ATA_IO_BASE + 4)
#define REG_LBA_HIGH  (ATA_IO_BASE + 5)
#define REG_DRIVE     (ATA_IO_BASE + 6)  /* drive select + top 4 bits of LBA */
#define REG_STATUS    (ATA_IO_BASE + 7)  /* read: status */
#define REG_COMMAND   (ATA_IO_BASE + 7)  /* write: command */
#define REG_ALTSTATUS ATA_CTRL_BASE      /* read: status without side effects */
#define REG_DEVCTRL   ATA_CTRL_BASE      /* write: device control */

/* ---- status bits ---- */

#define ST_ERR 0x01
#define ST_DRQ 0x08   /* data is ready to be moved */
#define ST_DF  0x20   /* drive fault */
#define ST_BSY 0x80   /* drive is busy */

#define DEVCTRL_NIEN 0x02  /* "do not send interrupts" */

/* ---- commands ---- */

#define CMD_READ_SECTORS  0x20
#define CMD_WRITE_SECTORS 0x30
#define CMD_CACHE_FLUSH   0xE7
#define CMD_IDENTIFY      0xEC

/* ---- limits ---- */

#define ATA_MAX_LBA28   0x10000000u  /* 2^28 */
#define WAIT_LOOPS      1000000u     /* bound on every wait loop */
#define FLUSH_LOOPS     4000000u     /* a cache flush can take longer */

/* Error codes (all negative). */
#define ATA_E_NODRIVE  (-1)
#define ATA_E_RANGE    (-2)
#define ATA_E_TIMEOUT  (-3)
#define ATA_E_DEVICE   (-4)   /* ERR or DF bit set */

static uint32_t drive_sectors[2];   /* 0 = drive absent */

/* Wait about 400 nanoseconds: four reads of the alternate status port. */
static void ata_delay400(void)
{
    inb(REG_ALTSTATUS);
    inb(REG_ALTSTATUS);
    inb(REG_ALTSTATUS);
    inb(REG_ALTSTATUS);
}

/* Pick master (0) or slave (1), then give the drive time to switch. */
static void ata_select(int drive, uint32_t lba_top)
{
    outb(REG_DRIVE, (uint8_t)(0xE0 | (drive << 4) | (lba_top & 0x0F)));
    ata_delay400();
}

/*
 * Wait until BSY is clear. Returns the last status byte, or -1 on timeout.
 */
static int ata_wait_not_busy(uint32_t loops)
{
    while (loops--) {
        uint8_t st = inb(REG_ALTSTATUS);
        if ((st & ST_BSY) == 0)
            return st;
    }
    return -1;
}

/*
 * Wait until BSY is clear, then until DRQ is set. Returns 0 when data is
 * ready, ATA_E_DEVICE if the drive reports an error, ATA_E_TIMEOUT if it
 * takes too long.
 */
static int ata_wait_drq(void)
{
    uint32_t loops = WAIT_LOOPS;
    while (loops--) {
        uint8_t st = inb(REG_ALTSTATUS);
        if (st & ST_BSY)
            continue;
        if (st & (ST_ERR | ST_DF))
            return ATA_E_DEVICE;
        if (st & ST_DRQ)
            return 0;
    }
    return ATA_E_TIMEOUT;
}

/* Wait for BSY clear and check the error bits (used after a write sector
 * and after the flush). */
static int ata_wait_done(uint32_t loops)
{
    int st = ata_wait_not_busy(loops);
    if (st < 0)
        return ATA_E_TIMEOUT;
    if (st & (ST_ERR | ST_DF))
        return ATA_E_DEVICE;
    return 0;
}

/* Fill the address registers and send a command (28-bit LBA). */
static void ata_start(int drive, uint32_t lba, uint32_t count, uint8_t cmd)
{
    ata_select(drive, lba >> 24);
    outb(REG_SECCOUNT, (uint8_t)count);   /* 256 is sent as 0 */
    outb(REG_LBA_LOW,  (uint8_t)(lba));
    outb(REG_LBA_MID,  (uint8_t)(lba >> 8));
    outb(REG_LBA_HIGH, (uint8_t)(lba >> 16));
    outb(REG_COMMAND, cmd);
    ata_delay400();
}

/* Check the arguments common to read and write. Returns 0 if fine. */
static int ata_check(int drive, uint32_t lba, uint32_t count)
{
    uint32_t total;

    if (drive < 0 || drive > 1)
        return ATA_E_NODRIVE;
    total = drive_sectors[drive];
    if (total == 0)
        return ATA_E_NODRIVE;
    if (lba >= ATA_MAX_LBA28 || lba >= total)
        return ATA_E_RANGE;
    if (count > total - lba)          /* overflow-safe */
        return ATA_E_RANGE;
    return 0;
}

/*
 * Probe one drive with IDENTIFY. Returns its sector count, or 0 if there
 * is no usable ATA disk. Fills 'model' (41 chars) with its name.
 */
static uint32_t ata_identify(int drive, char *model)
{
    uint16_t id[256];
    uint8_t st;
    int i;

    model[0] = '\0';

    ata_select(drive, 0);

    /* 0xFF means nothing is driving the bus (floating): no drive here. */
    st = inb(REG_ALTSTATUS);
    if (st == 0xFF || st == 0x00)
        return 0;

    outb(REG_SECCOUNT, 0);
    outb(REG_LBA_LOW,  0);
    outb(REG_LBA_MID,  0);
    outb(REG_LBA_HIGH, 0);
    outb(REG_COMMAND, CMD_IDENTIFY);
    ata_delay400();

    st = inb(REG_STATUS);
    if (st == 0x00 || st == 0xFF)
        return 0;                       /* no drive answered */

    /* Wait for BSY to clear. */
    {
        int s = ata_wait_not_busy(WAIT_LOOPS);
        if (s < 0)
            return 0;
    }

    /*
     * ATAPI (CD-ROM) and SATA devices put a signature in the LBA mid/high
     * registers (0x14/0xEB, 0x3C/0xC3). A plain ATA disk leaves them 0.
     * We only drive plain ATA, so anything else is rejected.
     */
    if (inb(REG_LBA_MID) != 0 || inb(REG_LBA_HIGH) != 0)
        return 0;

    if (ata_wait_drq() != 0)
        return 0;

    for (i = 0; i < 256; i++)
        id[i] = inw(REG_DATA);

    /* Words 27..46 hold the model name, two characters per word, swapped. */
    for (i = 0; i < 20; i++) {
        model[i * 2]     = (char)(id[27 + i] >> 8);
        model[i * 2 + 1] = (char)(id[27 + i] & 0xFF);
    }
    model[40] = '\0';
    for (i = 39; i >= 0 && (model[i] == ' ' || model[i] == '\0'); i--)
        model[i] = '\0';

    /* Word 49 bit 9 = LBA supported. Words 60..61 = sector count (LBA28). */
    if ((id[49] & (1 << 9)) == 0)
        return 0;
    {
        uint32_t sectors = (uint32_t)id[60] | ((uint32_t)id[61] << 16);
        if (sectors > ATA_MAX_LBA28 - 1)
            sectors = ATA_MAX_LBA28 - 1;
        return sectors;
    }
}

void ata_init(void)
{
    int drive;

    /* Polling only: tell the drives not to raise interrupts. */
    outb(REG_DEVCTRL, DEVCTRL_NIEN);

    for (drive = 0; drive < 2; drive++) {
        char model[41];
        drive_sectors[drive] = ata_identify(drive, model);
        if (drive_sectors[drive] != 0)
            kprintf("ata: drive %d: %s, %u sectors (%u KiB)\n",
                    drive, model, drive_sectors[drive],
                    drive_sectors[drive] / 2);
        else
            kprintf("ata: drive %d: not present\n", drive);
    }

    /* Leave the bus with a sane drive selected (and ignore stale state). */
    outb(REG_DEVCTRL, DEVCTRL_NIEN);
}

uint32_t ata_drive_sectors(int drive)
{
    if (drive < 0 || drive > 1)
        return 0;
    return drive_sectors[drive];
}

int ata_read_sectors(int drive, uint32_t lba, uint32_t count, void *buf)
{
    uint16_t *p = (uint16_t *)buf;
    int rc;

    if (count == 0)
        return 0;
    rc = ata_check(drive, lba, count);
    if (rc != 0)
        return rc;

    while (count > 0) {
        uint32_t chunk = count > 256 ? 256 : count;
        uint32_t s;

        ata_start(drive, lba, chunk, CMD_READ_SECTORS);

        for (s = 0; s < chunk; s++) {
            uint32_t w;
            rc = ata_wait_drq();
            if (rc != 0)
                return rc;
            for (w = 0; w < ATA_SECTOR_SIZE / 2; w++)
                *p++ = inw(REG_DATA);
            ata_delay400();
        }

        lba   += chunk;
        count -= chunk;
    }
    return 0;
}

int ata_write_sectors(int drive, uint32_t lba, uint32_t count, const void *buf)
{
    const uint16_t *p = (const uint16_t *)buf;
    int rc;

    if (count == 0)
        return 0;
    rc = ata_check(drive, lba, count);
    if (rc != 0)
        return rc;

    while (count > 0) {
        uint32_t chunk = count > 256 ? 256 : count;
        uint32_t s;

        ata_start(drive, lba, chunk, CMD_WRITE_SECTORS);

        for (s = 0; s < chunk; s++) {
            uint32_t w;
            rc = ata_wait_drq();
            if (rc != 0)
                return rc;
            for (w = 0; w < ATA_SECTOR_SIZE / 2; w++)
                outw(REG_DATA, *p++);
            ata_delay400();
            /* The drive now writes the sector; wait until it is done. */
            rc = ata_wait_done(WAIT_LOOPS);
            if (rc != 0)
                return rc;
        }

        lba   += chunk;
        count -= chunk;
    }

    /* Push the drive's own write cache out to the platters. */
    ata_select(drive, 0);
    outb(REG_COMMAND, CMD_CACHE_FLUSH);
    ata_delay400();
    return ata_wait_done(FLUSH_LOOPS);
}
