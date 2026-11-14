/*
 * ramfs.h: a read-only file system that lives inside a tar archive in RAM.
 *
 * Only vfs.c should include this. Everyone else uses vfs.h.
 *
 * At mount time we walk the archive ONCE and write down, for every file
 * and folder in it, a "node": its path, its size and where its bytes
 * start. After that, reading a file is just copying bytes from the
 * archive's memory; the archive itself is never changed.
 */

#ifndef SINOS_RAMFS_H
#define SINOS_RAMFS_H

#include <stdint.h>
#include "vfs.h"

/* One file or folder found in the archive. */
struct ramfs_node {
    char           path[VFS_MAX_PATH];  /* "/docs/about.txt", no trailing "/" */
    uint32_t       size;                /* bytes of content */
    int            is_dir;
    const uint8_t *data;                /* where the content starts (inside
                                           the archive); unused for folders */
};

/* Read the archive at base (size bytes) and build the node table.
 * Returns 0 on success, -1 if the archive is unusable. Needs the heap. */
int ramfs_mount(const void *base, uint32_t size);

/* Find the node with exactly this path. "/" is the root folder (a built-in
 * node, since a tar archive has no entry for it). Returns 0 if not found. */
const struct ramfs_node *ramfs_lookup(const char *path);

/* Copy up to len bytes of the node's content, starting at offset.
 * Returns the number of bytes copied (0 if offset is at or past the end). */
uint32_t ramfs_read(const struct ramfs_node *node, uint32_t offset,
                    void *buf, uint32_t len);

/* Entry number "index" directly inside the folder "dir" ("/" or a folder
 * path without trailing "/"). Returns the node, or 0 if there is none. */
const struct ramfs_node *ramfs_child(const char *dir, uint32_t index);

#endif
