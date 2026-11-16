/*
 * fat16.h: the FAT16 file system on a real (ATA) disk.
 *
 * Unlike the RAM disk, what is written here is still there after a
 * reboot. This driver sits on top of two functions from drivers/ata.c
 * (read sectors, write sectors) and knows nothing about the VFS or the
 * shell. Hooking it into those is a separate step.
 *
 * ---- THE API (everything a caller needs) -------------------------------
 *
 *   fat16_mount(drive)                 read and check the disk's boot record.
 *                                      Must succeed before anything else.
 *   fat16_stat(path, &ent)             is there a file or folder at path?
 *   fat16_readdir(dir, index, &ent)    the index-th entry of a folder
 *                                      (0, 1, 2, ... until it returns
 *                                      FAT16_ERR_NOENT)
 *   fat16_read(path, offset, buf, len) read up to len bytes from offset.
 *                                      Returns bytes read (0 at the end).
 *   fat16_create(path)                 make a new, empty file
 *   fat16_write(path, offset, buf, len) write len bytes at offset. The file
 *                                      grows if needed. offset may be at
 *                                      most the file's size (no holes).
 *                                      Returns bytes written.
 *   fat16_truncate(path)               cut a file down to 0 bytes.
 *                                      "Replace the contents" = truncate,
 *                                      then write at offset 0.
 *   fat16_delete(path)                 remove a file (not a folder)
 *
 * Paths: always start with "/", parts separated by "/": "/DOCS/NOTE.TXT".
 * "/" alone is the root folder. Only short "8.3" names work: up to 8
 * characters, then optionally a dot and up to 3 more. Lower-case letters
 * are accepted and turned into upper case ("/hello.txt" finds HELLO.TXT).
 * Long file names on the disk are skipped, never shown.
 *
 * Return values: 0 or a byte count on success, a negative FAT16_ERR_*
 * number on failure.
 *
 * Limits, on purpose for now:
 *   - One mounted disk at a time. No partition table: the FAT boot record
 *     must be in sector 0 of the drive.
 *   - No creating or deleting folders, no renaming, no dates (new files
 *     get one fixed date).
 *   - NOT safe to call from two tasks at once (it uses shared buffers and
 *     the ATA driver polls). The caller must make sure only one task is
 *     inside at a time.
 *   - Every call takes a path and looks it up again. There are no open
 *     file handles here; the VFS keeps those.
 */

#ifndef SINOS_FAT16_H
#define SINOS_FAT16_H

#include <stdint.h>

#define FAT16_OK             0
#define FAT16_ERR_IO        -1   /* the disk driver reported an error */
#define FAT16_ERR_NOFS      -2   /* not mounted, or not a FAT16 disk we accept */
#define FAT16_ERR_CORRUPT   -3   /* the disk holds numbers that cannot be right */
#define FAT16_ERR_NOENT     -4   /* no such file or folder (or end of a listing) */
#define FAT16_ERR_EXISTS    -5   /* create: the name is already taken */
#define FAT16_ERR_NAME      -6   /* bad path or not a valid 8.3 name */
#define FAT16_ERR_ISDIR     -7   /* a file was needed, this is a folder */
#define FAT16_ERR_NOTDIR    -8   /* a folder was needed, this is a file */
#define FAT16_ERR_NOSPACE   -9   /* disk or root folder is full */
#define FAT16_ERR_RANGE     -10  /* offset past the end, or length too big */

#define FAT16_NAME_MAX 13        /* "FILENAME.EXT" + the 0 byte at the end */

/* One entry of a folder, as handed to the caller. */
struct fat16_dirent {
    char     name[FAT16_NAME_MAX];   /* "HELLO.TXT", "DOCS" */
    uint8_t  is_dir;                 /* 1 = folder, 0 = file */
    uint32_t size;                   /* bytes (0 for folders) */
};

int fat16_mount(int drive);
int fat16_is_mounted(void);

int fat16_stat(const char *path, struct fat16_dirent *out);
int fat16_readdir(const char *dir_path, uint32_t index, struct fat16_dirent *out);
int fat16_read(const char *path, uint32_t offset, void *buf, uint32_t len);

int fat16_create(const char *path);
int fat16_write(const char *path, uint32_t offset, const void *buf, uint32_t len);
int fat16_truncate(const char *path);
int fat16_delete(const char *path);

/* The boot self-test (fs/fat16_test.c). Does something only in a kernel
 * built with: make DISK_TEST=1. Returns the number of failed checks. */
int fat16_selftest(void);

#endif
