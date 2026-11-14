/*
 * vfs.c: the front desk of the file system.
 *
 * The VFS does three jobs:
 *   1. Check what callers hand in (paths, fd numbers, buffers). A caller
 *      may be buggy, and later it may be a ring-3 program, so nothing is
 *      trusted.
 *   2. Keep the table of open files (the fd table).
 *   3. Pass the real work to whichever file system is mounted. Today
 *      that is always ramfs.c. The mounted file system is described by a
 *      small struct of function pointers (the "ops"): that is the whole
 *      trick of a VFS. To add a disk file system later, you write another
 *      set of ops, and the callers above never notice.
 *
 * The VFS never looks inside the RAM disk. Only ramfs.c does.
 */

#include <stdint.h>
#include "vfs.h"
#include "ramfs.h"
#include "string.h"

/* What a mounted file system must be able to do. A "node" is whatever the
 * file system uses to stand for one file or folder (here: a ramfs_node). */
struct fs_ops {
    const void *(*lookup)(const char *path);
    uint32_t    (*read)(const void *node, uint32_t offset, void *buf, uint32_t len);
    const void *(*child)(const char *dir, uint32_t index);
    int         (*is_dir)(const void *node);
    uint32_t    (*size)(const void *node);
    const char *(*path)(const void *node);
};

/* ---- the ramfs adapter: small wrappers that fit ramfs into fs_ops ---- */

static const void *r_lookup(const char *p) { return ramfs_lookup(p); }
static uint32_t r_read(const void *n, uint32_t o, void *b, uint32_t l)
{
    return ramfs_read(n, o, b, l);
}
static const void *r_child(const char *d, uint32_t i) { return ramfs_child(d, i); }
static int r_is_dir(const void *n)
{
    return ((const struct ramfs_node *)n)->is_dir;
}
static uint32_t r_size(const void *n)
{
    return ((const struct ramfs_node *)n)->size;
}
static const char *r_path(const void *n)
{
    return ((const struct ramfs_node *)n)->path;
}

static const struct fs_ops ramfs_ops = {
    r_lookup, r_read, r_child, r_is_dir, r_size, r_path
};

/* ---- state ------------------------------------------------------------ */

/* The mounted file system, or 0 if none. We have one, mounted at "/". */
static const struct fs_ops *mounted;

/* One slot per open file. "node" is 0 when the slot is free. */
struct open_file {
    const void *node;      /* which file this fd refers to */
    uint32_t    offset;    /* the bookmark: how much was read already */
};
static struct open_file fd_table[VFS_MAX_FDS];

/* ---- helpers ---------------------------------------------------------- */

/*
 * Check a path and copy it into "out" in clean form (a trailing "/" is
 * removed, except for the root "/" itself). Refuses: NULL, empty, not
 * starting with "/" (relative), and anything of VFS_MAX_PATH characters or
 * more. Returns 0 if fine, -1 if refused.
 */
static int clean_path(const char *path, char out[VFS_MAX_PATH])
{
    if (!path || path[0] != '/')           /* catches NULL, "", "docs/x" */
        return -1;

    /* strnlen never reads past the limit, even if the string is not
     * properly ended. */
    size_t len = strnlen(path, VFS_MAX_PATH);
    if (len >= VFS_MAX_PATH)
        return -1;

    memcpy(out, path, len + 1);
    while (len > 1 && out[len - 1] == '/')
        out[--len] = 0;
    return 0;
}

static int fd_is_open(int fd)
{
    return fd >= 0 && fd < VFS_MAX_FDS && fd_table[fd].node != 0;
}

static void fill_stat(const void *node, struct vfs_stat *st)
{
    if (!st)
        return;
    st->is_dir = mounted->is_dir(node);
    st->size   = st->is_dir ? 0 : mounted->size(node);
}

/* ---- the public functions --------------------------------------------- */

void vfs_init(void)
{
    mounted = 0;
    for (int i = 0; i < VFS_MAX_FDS; i++) {
        fd_table[i].node   = 0;
        fd_table[i].offset = 0;
    }
}

int vfs_mount_ramfs(const void *base, uint32_t size)
{
    if (mounted)
        return -1;
    if (ramfs_mount(base, size) != 0)
        return -1;
    mounted = &ramfs_ops;
    return 0;
}

int vfs_open(const char *path)
{
    char p[VFS_MAX_PATH];
    if (!mounted || clean_path(path, p) != 0)
        return -1;

    const void *node = mounted->lookup(p);
    if (!node || mounted->is_dir(node))     /* missing, or a folder */
        return -1;

    for (int fd = 0; fd < VFS_MAX_FDS; fd++) {
        if (!fd_table[fd].node) {
            fd_table[fd].node   = node;
            fd_table[fd].offset = 0;
            return fd;
        }
    }
    return -1;                              /* table full */
}

int vfs_read(int fd, void *buf, uint32_t len)
{
    if (!fd_is_open(fd))
        return -1;
    if (len == 0)
        return 0;
    if (!buf)
        return -1;
    /* Results are returned as an int, so cap one read at a size that
     * always fits. */
    if (len > 0x7FFFFFFFu)
        len = 0x7FFFFFFFu;

    struct open_file *f = &fd_table[fd];
    uint32_t got = mounted->read(f->node, f->offset, buf, len);
    f->offset += got;                       /* move the bookmark */
    return (int)got;
}

int vfs_close(int fd)
{
    if (!fd_is_open(fd))
        return -1;
    fd_table[fd].node   = 0;
    fd_table[fd].offset = 0;
    return 0;
}

int vfs_stat(const char *path, struct vfs_stat *st)
{
    char p[VFS_MAX_PATH];
    if (!mounted || !st || clean_path(path, p) != 0)
        return -1;

    const void *node = mounted->lookup(p);
    if (!node)
        return -1;
    fill_stat(node, st);
    return 0;
}

int vfs_readdir(const char *path, uint32_t index, char *name_out,
                struct vfs_stat *st)
{
    char p[VFS_MAX_PATH];
    if (!mounted || !name_out || clean_path(path, p) != 0)
        return -1;

    const void *dir = mounted->lookup(p);
    if (!dir || !mounted->is_dir(dir))
        return -1;

    const void *child = mounted->child(p, index);
    if (!child)
        return -1;

    /* Give back only the last part of the path: "/docs/about.txt" ->
     * "about.txt". */
    const char *full = mounted->path(child);
    const char *leaf = strrchr(full, '/') + 1;
    strncpy(name_out, leaf, VFS_MAX_PATH - 1);
    name_out[VFS_MAX_PATH - 1] = 0;

    fill_stat(child, st);
    return 0;
}
