/*
 * vfs.c: the front desk of the file system.
 *
 * The VFS does four jobs:
 *   1. Check what callers hand in (paths, fd numbers, buffers). A caller
 *      may be buggy, and later it may be a ring-3 program, so nothing is
 *      trusted.
 *   2. Keep the table of open files (the fd table).
 *   3. Decide which storage room a path belongs to:
 *        "/disk" and everything under "/disk/"  -> the real FAT16 disk
 *        everything else                        -> the RAM disk (ramfs.c)
 *      The RAM disk is described by a small struct of function pointers
 *      (the "ops"): that is the trick of a VFS. The FAT16 disk is reached
 *      through its own path-based functions (fat16.h), which have no
 *      handles, so for disk files the fd table remembers the path instead.
 *   4. Guard the disk with a lock. fat16.c is not safe for two tasks at
 *      once (shared sector buffers, polling ATA driver), so every call
 *      into it happens while holding "disk_lock": the one bathroom key.
 *
 * The VFS never looks inside the RAM disk or the FAT16 disk. Only ramfs.c
 * and fat16.c do.
 */

#include <stdint.h>
#include "vfs.h"
#include "ramfs.h"
#include "fat16.h"
#include "lock.h"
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

/* The RAM disk, mounted at "/", or 0 if none. */
static const struct fs_ops *mounted;

/* 1 once the FAT16 disk is available at "/disk". */
static int disk_mounted;

/*
 * The disk key. Held only for the length of one fat16_* call (or one whole
 * write job). Never held while calling another vfs_* function, and never
 * taken twice by the same task: that would wait for itself forever.
 * (The boot self-test fat16_selftest() skips the lock on purpose: it runs
 * before interrupts are on, when only one task exists.)
 */
static struct mutex disk_lock = MUTEX_INIT;

/* One slot per open file. "used" is 0 when the slot is free. */
struct open_file {
    int         used;                  /* 1 = this slot holds an open file */
    int         on_disk;               /* 1 = FAT16 file, 0 = RAM disk file */
    const void *node;                  /* RAM disk: which file this is */
    char        disk_path[VFS_MAX_PATH]; /* disk: the FAT16 path ("/docs/a.txt") */
    uint32_t    offset;                /* the bookmark: how much was read already */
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

/*
 * Which room does this cleaned path belong to? Returns 1 if it is the disk:
 * the path is exactly "/disk" or starts with "/disk/". Then "disk_out"
 * gets the path with the "/disk" part cut off: "/disk" -> "/",
 * "/disk/docs/note.txt" -> "/docs/note.txt". Returns 0 for everything else
 * (so "/diskette" stays on the RAM disk).
 */
static int disk_route(const char *p, char disk_out[VFS_MAX_PATH])
{
    if (strncmp(p, "/disk", 5) != 0)
        return 0;
    if (p[5] == 0) {
        disk_out[0] = '/';
        disk_out[1] = 0;
        return 1;
    }
    if (p[5] != '/')
        return 0;
    memcpy(disk_out, p + 5, strlen(p + 5) + 1);
    return 1;
}

static int fd_is_open(int fd)
{
    return fd >= 0 && fd < VFS_MAX_FDS && fd_table[fd].used;
}

static void free_fd(int fd)
{
    fd_table[fd].used    = 0;
    fd_table[fd].on_disk = 0;
    fd_table[fd].node    = 0;
    fd_table[fd].offset  = 0;
    fd_table[fd].disk_path[0] = 0;
}

static void fill_stat(const void *node, struct vfs_stat *st)
{
    if (!st)
        return;
    st->is_dir = mounted->is_dir(node);
    st->size   = st->is_dir ? 0 : mounted->size(node);
}

static void fill_stat_disk(const struct fat16_dirent *e, struct vfs_stat *st)
{
    if (!st)
        return;
    st->is_dir = e->is_dir ? 1 : 0;
    st->size   = st->is_dir ? 0 : e->size;
}

/* ---- the public functions --------------------------------------------- */

void vfs_init(void)
{
    mounted = 0;
    disk_mounted = 0;
    for (int i = 0; i < VFS_MAX_FDS; i++)
        free_fd(i);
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

int vfs_mount_fat16(void)
{
    /* fat16_mount already did the real work; we only note that "/disk"
     * may be used from now on. */
    disk_mounted = 1;
    return 0;
}

int vfs_open(const char *path)
{
    char p[VFS_MAX_PATH];
    char dp[VFS_MAX_PATH];
    if (clean_path(path, p) != 0)
        return -1;

    int on_disk = disk_route(p, dp);
    const void *node = 0;
    if (on_disk) {
        struct fat16_dirent ent;
        if (!disk_mounted)
            return -1;
        mutex_lock(&disk_lock);
        int r = fat16_stat(dp, &ent);
        mutex_unlock(&disk_lock);
        if (r != 0 || ent.is_dir)           /* missing, or a folder */
            return -1;
    } else {
        if (!mounted)
            return -1;
        node = mounted->lookup(p);
        if (!node || mounted->is_dir(node)) /* missing, or a folder */
            return -1;
    }

    for (int fd = 0; fd < VFS_MAX_FDS; fd++) {
        if (!fd_table[fd].used) {
            fd_table[fd].used    = 1;
            fd_table[fd].on_disk = on_disk;
            fd_table[fd].node    = node;
            fd_table[fd].offset  = 0;
            if (on_disk)
                memcpy(fd_table[fd].disk_path, dp, strlen(dp) + 1);
            else
                fd_table[fd].disk_path[0] = 0;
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
    if (f->on_disk) {
        /* FAT16 has no handles: it looks the path up again on every read. */
        mutex_lock(&disk_lock);
        int got = fat16_read(f->disk_path, f->offset, buf, len);
        mutex_unlock(&disk_lock);
        if (got < 0)
            return got;                     /* the disk's error number */
        f->offset += (uint32_t)got;
        return got;
    }

    uint32_t got = mounted->read(f->node, f->offset, buf, len);
    f->offset += got;                       /* move the bookmark */
    return (int)got;
}

int vfs_close(int fd)
{
    if (!fd_is_open(fd))
        return -1;
    free_fd(fd);
    return 0;
}

int vfs_stat(const char *path, struct vfs_stat *st)
{
    char p[VFS_MAX_PATH];
    char dp[VFS_MAX_PATH];
    if (!st || clean_path(path, p) != 0)
        return -1;

    if (disk_route(p, dp)) {
        if (!disk_mounted)
            return -1;
        if (strcmp(p, "/disk") == 0) {      /* the mount point itself */
            st->is_dir = 1;
            st->size   = 0;
            return 0;
        }
        struct fat16_dirent ent;
        mutex_lock(&disk_lock);
        int r = fat16_stat(dp, &ent);
        mutex_unlock(&disk_lock);
        if (r != 0)
            return -1;
        fill_stat_disk(&ent, st);
        return 0;
    }

    if (!mounted)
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
    char dp[VFS_MAX_PATH];
    if (!name_out || clean_path(path, p) != 0)
        return -1;

    if (disk_route(p, dp)) {
        if (!disk_mounted)
            return -1;
        struct fat16_dirent ent;
        mutex_lock(&disk_lock);
        int r = fat16_readdir(dp, index, &ent);
        mutex_unlock(&disk_lock);
        if (r != 0)
            return -1;
        strncpy(name_out, ent.name, VFS_MAX_PATH - 1);
        name_out[VFS_MAX_PATH - 1] = 0;
        fill_stat_disk(&ent, st);
        return 0;
    }

    if (!mounted)
        return -1;
    const void *dir = mounted->lookup(p);
    if (!dir || !mounted->is_dir(dir))
        return -1;

    const void *child = mounted->child(p, index);
    if (!child) {
        /* The root folder gets one extra entry after the RAM disk's own
         * ones: the folder "disk", where the real disk is mounted. */
        if (disk_mounted && strcmp(p, "/") == 0) {
            uint32_t count = 0;
            while (mounted->child(p, count))
                count++;
            if (index == count) {
                memcpy(name_out, "disk", 5);   /* 4 letters + the 0 byte */
                if (st) {
                    st->is_dir = 1;
                    st->size   = 0;
                }
                return 0;
            }
        }
        return -1;
    }

    /* Give back only the last part of the path: "/docs/about.txt" ->
     * "about.txt". */
    const char *full = mounted->path(child);
    const char *leaf = strrchr(full, '/') + 1;
    strncpy(name_out, leaf, VFS_MAX_PATH - 1);
    name_out[VFS_MAX_PATH - 1] = 0;

    fill_stat(child, st);
    return 0;
}

/*
 * Check the path of a write-type call. Returns 1 and fills "dp" if it is a
 * disk path we may change. Otherwise returns 0 and puts the error to give
 * the caller in *err.
 */
static int writable_path(const char *path, char dp[VFS_MAX_PATH], int *err)
{
    char p[VFS_MAX_PATH];
    if (clean_path(path, p) != 0) {
        *err = VFS_ERR_BADPATH;
        return 0;
    }
    if (!disk_route(p, dp)) {
        *err = VFS_ERR_READONLY;            /* RAM disk: look, do not touch */
        return 0;
    }
    if (!disk_mounted) {
        *err = -1;
        return 0;
    }
    return 1;
}

int vfs_write_file(const char *path, const void *buf, uint32_t len, int append)
{
    char dp[VFS_MAX_PATH];
    int err;
    if (!writable_path(path, dp, &err))
        return err;
    if (len > 0x7FFFFFFFu || (len > 0 && !buf))
        return FAT16_ERR_RANGE;

    /* One lock for the whole create / truncate / write story, so nobody
     * can look at the file in a half-done state between the steps. */
    int result;
    struct fat16_dirent ent;

    mutex_lock(&disk_lock);
    int r = fat16_stat(dp, &ent);
    if (r == FAT16_ERR_NOENT) {
        r = fat16_create(dp);               /* new file, size 0 */
        ent.size   = 0;
        ent.is_dir = 0;
    }
    if (r != 0) {
        result = r;
    } else if (ent.is_dir) {
        result = FAT16_ERR_ISDIR;
    } else {
        uint32_t at = 0;                    /* where in the file we write */
        result = 0;
        if (append)
            at = ent.size;                  /* just after the last byte */
        else if (ent.size > 0)
            result = fat16_truncate(dp);    /* replace: empty it first */
        if (result == 0)
            result = fat16_write(dp, at, buf, len);
    }
    mutex_unlock(&disk_lock);
    return result;
}

int vfs_remove(const char *path)
{
    char dp[VFS_MAX_PATH];
    int err;
    if (!writable_path(path, dp, &err))
        return err;

    mutex_lock(&disk_lock);
    int r = fat16_delete(dp);
    mutex_unlock(&disk_lock);
    return r;
}

const char *vfs_strerror(int err)
{
    switch (err) {
    case VFS_ERR_READONLY:
        return "the RAM disk at / is read-only; write under /disk";
    case VFS_ERR_BADPATH:
        return "not a usable path";
    case FAT16_ERR_IO:      /* -1 is also what we return if /disk is not mounted */
        return "the disk reported an error or is not mounted";
    case FAT16_ERR_NOFS:
        return "no usable disk is mounted";
    case FAT16_ERR_CORRUPT:
        return "the disk contents look damaged";
    case FAT16_ERR_NOENT:
        return "no such file or folder";
    case FAT16_ERR_EXISTS:
        return "name already taken";
    case FAT16_ERR_NAME:
        return "not a valid 8.3 name (up to 8 letters, a dot, up to 3)";
    case FAT16_ERR_ISDIR:
        return "that is a folder, a file was needed";
    case FAT16_ERR_NOTDIR:
        return "that is a file, a folder was needed";
    case FAT16_ERR_NOSPACE:
        return "disk full";
    case FAT16_ERR_RANGE:
        return "offset or length out of range";
    default:
        return "unknown error";
    }
}
