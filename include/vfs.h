/*
 * vfs.h: the virtual file system (VFS).
 *
 * Real-world picture: the library's front desk. You say "I would like the
 * book called /docs/about.txt". You do not care which shelf it sits on,
 * or whether the library keeps it in the basement or in the main hall.
 * The desk (the VFS) knows how to fetch it. There are two storage rooms:
 *   - the RAM disk (see ramfs.h), mounted at "/". Read-only, gone at reboot.
 *   - the real hard disk (see fat16.h), mounted at "/disk". You can read AND
 *     write it, and what you write is still there after a reboot.
 * Callers only ever talk to the desk, so they do not care which room a
 * path lives in: "/disk/docs/note.txt" simply goes to the disk room.
 *
 * Words:
 *   PATH  = the address of a file, always starting with "/", with "/"
 *           between folders: "/readme.txt", "/docs/about.txt".
 *   FD    = "file descriptor": a small number the VFS gives you after
 *           open(). It is your ticket for that opened file. Like a
 *           library card number written on your loan slip.
 *   OFFSET= how far into the file you have already read. Each open file
 *           has its own. Like a bookmark.
 *
 * Return values: functions that can fail return -1 (or a negative
 * number). Nothing here panics because of a caller's mistake: bad
 * paths, bad fd numbers and so on are refused politely.
 */

#ifndef SINOS_VFS_H
#define SINOS_VFS_H

#include <stdint.h>

#define VFS_MAX_PATH 128   /* longest path, counting the ending 0 byte */
#define VFS_MAX_FDS  16    /* how many files may be open at once */

/* Error numbers of the write functions. A path on the disk can also give
 * back any FAT16_ERR_* number (see fat16.h) unchanged. All are negative.
 * vfs_strerror() turns any of them into words. */
#define VFS_ERR_READONLY -100   /* the path is on the RAM disk: cannot be changed */
#define VFS_ERR_BADPATH  -101   /* not a usable path at all */

/* What stat() and readdir() tell you about one file or folder. */
struct vfs_stat {
    uint32_t size;         /* bytes of content (0 for a folder) */
    int      is_dir;       /* 1 = folder, 0 = ordinary file */
};

/* Reset the VFS: no storage mounted, no files open. */
void vfs_init(void);

/* Mount a RAM disk that is a tar archive sitting in memory at "base",
 * "size" bytes long, as the root folder "/". Returns 0 on success, -1 if
 * it cannot be used (or if something is already mounted). */
int vfs_mount_ramfs(const void *base, uint32_t size);

/* Mount the FAT16 disk (already mounted with fat16_mount) at "/disk". Call
 * it only after fat16_mount succeeded. Afterwards "disk" shows up in a
 * listing of "/". Returns 0. */
int vfs_mount_fat16(void);

/* Open a file for reading. Returns an fd (0 or more), or -1 if the path
 * is bad, the file does not exist, it is a folder, or too many files are
 * already open. */
int vfs_open(const char *path);

/* Read up to len bytes from the fd's current position into buf, and move
 * the position forward by what was read. Returns the number of bytes
 * read, 0 at the end of the file, -1 for a bad fd or bad buffer, or (for a
 * file on the disk) a negative FAT16_ERR_* number if the disk failed. */
int vfs_read(int fd, void *buf, uint32_t len);

/* Close the fd. Returns 0, or -1 if it was not open. */
int vfs_close(int fd);

/* Fill in *st for the file or folder at path. Returns 0, or -1. */
int vfs_stat(const char *path, struct vfs_stat *st);

/* List a folder. Asks for entry number "index" (0 = first) of the folder
 * at "path". On success: copies the entry's own name (not the whole path)
 * into name_out, which must have room for VFS_MAX_PATH characters, fills
 * *st (may be NULL), and returns 0. Returns -1 when index is past the
 * last entry, or the path is not a folder. Call with index = 0, 1, 2...
 * until it returns -1. */
int vfs_readdir(const char *path, uint32_t index, char *name_out,
                struct vfs_stat *st);

/* Write data to a file under /disk. If the file does not exist it is
 * created. append = 0: the old contents are replaced. append = 1: the data
 * is added to the end. Returns the number of bytes written, or a negative
 * error: VFS_ERR_READONLY (path is on the RAM disk), VFS_ERR_BADPATH, -1 if
 * the disk is not mounted, or a FAT16_ERR_*. The disk lock is held for the
 * whole job, so another task never sees a half-finished file. */
int vfs_write_file(const char *path, const void *buf, uint32_t len, int append);

/* Delete a file under /disk. Returns 0 or a negative error, as above. */
int vfs_remove(const char *path);

/* Short plain-words text for any error number from the functions above.
 * Never returns NULL. */
const char *vfs_strerror(int err);

#endif
