/*
 * vfs.h: the virtual file system (VFS).
 *
 * Real-world picture: the library's front desk. You say "I would like the
 * book called /docs/about.txt". You do not care which shelf it sits on,
 * or whether the library keeps it in the basement or in the main hall.
 * The desk (the VFS) knows how to fetch it. Today the only storage is a
 * RAM disk (see ramfs.h). Later it could be a real disk, and every caller
 * would keep working unchanged, because callers only ever talk to the
 * desk.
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

/* Open a file for reading. Returns an fd (0 or more), or -1 if the path
 * is bad, the file does not exist, it is a folder, or too many files are
 * already open. */
int vfs_open(const char *path);

/* Read up to len bytes from the fd's current position into buf, and move
 * the position forward by what was read. Returns the number of bytes
 * read, 0 at the end of the file, or -1 for a bad fd or bad buffer. */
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

#endif
