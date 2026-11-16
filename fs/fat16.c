/*
 * fat16.c: the FAT16 file system, on top of the ATA disk driver.
 *
 * How a FAT16 disk is laid out (sector numbers grow to the right):
 *
 *   +-------------+---------+---------+-------------+----------------------+
 *   | boot record | FAT #1  | FAT #2  | root folder | data area: clusters  |
 *   | (sector 0)  |         | (a copy)| (fixed size)| 2, 3, 4, ...         |
 *   +-------------+---------+---------+-------------+----------------------+
 *
 *   - The BOOT RECORD says how big each part is.
 *   - The data area is cut into CLUSTERS (a few sectors each). A file's
 *     bytes live in clusters, which need not be next to each other.
 *   - The FAT (file allocation table) has one 16-bit number per cluster:
 *     "the file continues in cluster N", or "this is the last one"
 *     (0xFFF8 or more), or 0 = "free". Following those numbers is
 *     following a CLUSTER CHAIN. There are two copies of the FAT and both
 *     must always say the same.
 *   - A FOLDER is a list of 32-byte entries: name (8+3 letters), flags,
 *     first cluster, size. The root folder has its own fixed area; every
 *     other folder is stored in clusters, like a file.
 *
 *   Real-world picture: a book whose pages are shuffled. The folder entry
 *   says "starts on page 7". At the bottom of each page a note says which
 *   page comes next. The FAT is the list of all those notes.
 *
 * NEVER TRUST THE DISK.
 *   Every number read from the disk (sizes, cluster numbers, counts) is
 *   checked before it is used, the same way fs/ramfs.c and proc/elf.c
 *   check theirs. Limits are compared with subtraction ("len > size -
 *   offset" after checking "offset <= size"), never with an addition that
 *   could wrap around. Every chain walk has a step limit, so a chain that
 *   loops back on itself cannot hang the kernel.
 */

#include <stdint.h>
#include "fat16.h"
#include "ata.h"
#include "kprintf.h"
#include "string.h"

#define SECTOR        512u
#define ENT_SIZE      32u
#define ENTS_PER_SEC  (SECTOR / ENT_SIZE)      /* 16 */

/* Folder entry: byte positions and flag bits. */
#define E_NAME    0      /* 11 bytes: 8 name + 3 extension, space padded */
#define E_ATTR    11
#define E_TIME    22
#define E_DATE    24
#define E_CLUS    26     /* first cluster (16 bits) */
#define E_SIZE    28     /* size in bytes (32 bits) */

#define ATTR_VOLUME  0x08
#define ATTR_DIR     0x10
#define ATTR_ARCHIVE 0x20
#define ATTR_LFN     0x0F    /* a long-file-name piece: skipped */

#define FAT_EOC   0xFFF8u    /* this or more = end of chain */
#define PATH_MAX_LEN 256u

/* Everything we learned from the boot record. All checked in mount. */
static struct {
    int      mounted;
    int      drive;
    uint32_t total;          /* sectors in the file system */
    uint32_t spc;            /* sectors per cluster (power of two) */
    uint32_t cluster_bytes;
    uint32_t nfats;          /* copies of the FAT (1 or 2) */
    uint32_t fat_start;      /* first sector of FAT #1 */
    uint32_t fat_size;       /* sectors per FAT */
    uint32_t root_start;     /* first sector of the root folder */
    uint32_t root_sectors;
    uint32_t data_start;     /* first sector of cluster 2 */
    uint32_t clusters;       /* how many data clusters exist */
    uint32_t next_free;      /* where the next search for a free cluster starts */
} fs;

/* Three one-sector buffers, each for one job, so that reading the FAT
 * never destroys a folder sector we are in the middle of. */
static uint8_t  fat_buf[SECTOR];
static uint32_t fat_buf_sec;         /* which sector OF THE FAT is in fat_buf */
static int      fat_buf_valid;
static uint8_t  dir_buf[SECTOR];
static uint8_t  data_buf[SECTOR];

/* ---- small helpers ---------------------------------------------------- */

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* Read / write one sector, refusing any sector outside the file system. */
static int rd(uint32_t lba, void *buf)
{
    if (lba >= fs.total)
        return FAT16_ERR_CORRUPT;
    return ata_read_sectors(fs.drive, lba, 1, buf) == 0 ? 0 : FAT16_ERR_IO;
}
static int wr(uint32_t lba, const void *buf)
{
    if (lba >= fs.total)
        return FAT16_ERR_CORRUPT;
    return ata_write_sectors(fs.drive, lba, 1, buf) == 0 ? 0 : FAT16_ERR_IO;
}

/* Is c the number of a real data cluster? (They are numbered from 2.) */
static int clus_ok(uint32_t c)
{
    return c >= 2 && c - 2 < fs.clusters;
}

/* First sector of a cluster. Only call with clus_ok(c). */
static uint32_t clus_lba(uint32_t c)
{
    return fs.data_start + (c - 2) * fs.spc;
}

/* ---- the FAT ---------------------------------------------------------- */

/* Bring the FAT sector that holds cluster c's number into fat_buf. */
static int fat_load(uint32_t c)
{
    uint32_t sec = c / (SECTOR / 2);          /* 256 numbers per sector */
    if (sec >= fs.fat_size)
        return FAT16_ERR_CORRUPT;
    if (fat_buf_valid && fat_buf_sec == sec)
        return 0;
    fat_buf_valid = 0;
    int r = rd(fs.fat_start + sec, fat_buf);
    if (r)
        return r;
    fat_buf_sec = sec;
    fat_buf_valid = 1;
    return 0;
}

static int fat_get(uint32_t c, uint16_t *out)
{
    if (!clus_ok(c))
        return FAT16_ERR_CORRUPT;
    int r = fat_load(c);
    if (r)
        return r;
    *out = rd16(fat_buf + (c % (SECTOR / 2)) * 2);
    return 0;
}

/* Change cluster c's number, in EVERY copy of the FAT. */
static int fat_set(uint32_t c, uint16_t value)
{
    if (!clus_ok(c))
        return FAT16_ERR_CORRUPT;
    int r = fat_load(c);
    if (r)
        return r;
    wr16(fat_buf + (c % (SECTOR / 2)) * 2, value);
    for (uint32_t i = 0; i < fs.nfats; i++) {
        r = wr(fs.fat_start + i * fs.fat_size + fat_buf_sec, fat_buf);
        if (r) {
            fat_buf_valid = 0;
            return r;
        }
    }
    return 0;
}

/* The cluster after c in its chain: 0 if c is the last one. */
static int fat_next(uint32_t c, uint16_t *next)
{
    uint16_t v;
    int r = fat_get(c, &v);
    if (r)
        return r;
    if (v >= FAT_EOC) {
        *next = 0;
        return 0;
    }
    if (!clus_ok(v))                 /* free, "bad" or out of range */
        return FAT16_ERR_CORRUPT;
    *next = v;
    return 0;
}

/* Find a free cluster and mark it "last of a chain". */
static int alloc_cluster(uint16_t *out)
{
    for (uint32_t n = 0; n < fs.clusters; n++) {
        uint32_t c = 2 + (fs.next_free + n) % fs.clusters;
        uint16_t v;
        int r = fat_get(c, &v);
        if (r)
            return r;
        if (v == 0) {
            r = fat_set(c, 0xFFFF);
            if (r)
                return r;
            fs.next_free = (c - 2 + 1) % fs.clusters;
            *out = (uint16_t)c;
            return 0;
        }
    }
    return FAT16_ERR_NOSPACE;
}

/* Give every cluster of a chain back (set its number to 0 = free). */
static int free_chain(uint32_t first)
{
    uint32_t c = first;
    for (uint32_t steps = 0; c != 0; steps++) {
        uint16_t next;
        if (steps >= fs.clusters)
            return FAT16_ERR_CORRUPT;        /* the chain loops */
        int r = fat_next(c, &next);
        if (r)
            return r;
        r = fat_set(c, 0);
        if (r)
            return r;
        if (c - 2 < fs.next_free)
            fs.next_free = c - 2;
        c = next;
    }
    return 0;
}

/* ---- names ------------------------------------------------------------ */

static int name_char_ok(char ch)
{
    if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9'))
        return 1;
    return ch != 0 && strchr("!#$%&'()-@^_`{}~", ch) != 0;
}

/*
 * Turn one path part ("hello.txt", len 9) into the 11 bytes a folder
 * entry stores: "HELLO   TXT". Refuses anything that is not a plain 8.3
 * name, which includes "." and "..".
 */
static int to_name11(const char *s, uint32_t len, uint8_t out[11])
{
    uint32_t base = 0, ext = 0;
    int in_ext = 0;

    memset(out, ' ', 11);
    for (uint32_t i = 0; i < len; i++) {
        char ch = s[i];
        if (ch == '.') {
            if (in_ext || base == 0)
                return FAT16_ERR_NAME;
            in_ext = 1;
            continue;
        }
        if (ch >= 'a' && ch <= 'z')
            ch = (char)(ch - 'a' + 'A');
        if (!name_char_ok(ch))
            return FAT16_ERR_NAME;
        if (!in_ext) {
            if (base >= 8)
                return FAT16_ERR_NAME;
            out[base++] = (uint8_t)ch;
        } else {
            if (ext >= 3)
                return FAT16_ERR_NAME;
            out[8 + ext++] = (uint8_t)ch;
        }
    }
    if (base == 0 || (in_ext && ext == 0))
        return FAT16_ERR_NAME;
    return 0;
}

/* The other way: "HELLO   TXT" -> "HELLO.TXT". Bytes that are not plain
 * printable text become '_', so a damaged name cannot mess up the screen. */
static void from_name11(const uint8_t *n, char out[FAT16_NAME_MAX])
{
    uint32_t k = 0;
    for (uint32_t i = 0; i < 8 && n[i] != ' '; i++)
        out[k++] = (n[i] > 0x20 && n[i] < 0x7F) ? (char)n[i] : '_';
    if (n[8] != ' ') {
        out[k++] = '.';
        for (uint32_t i = 8; i < 11 && n[i] != ' '; i++)
            out[k++] = (n[i] > 0x20 && n[i] < 0x7F) ? (char)n[i] : '_';
    }
    out[k] = 0;
}

/* ---- walking a folder, one sector at a time ---------------------------- */

struct dir_iter {
    uint32_t dir;      /* first cluster of the folder, 0 = the root folder */
    uint32_t clus;     /* cluster we are in (not used for the root) */
    uint32_t sec;      /* next sector: inside the root area / inside clus */
    uint32_t hops;     /* clusters followed so far (loop guard) */
    uint32_t lba;      /* the sector dir_next() just chose */
};

static int dir_open(struct dir_iter *it, uint32_t dir)
{
    if (dir != 0 && !clus_ok(dir))
        return FAT16_ERR_CORRUPT;
    it->dir = dir;
    it->clus = dir;
    it->sec = 0;
    it->hops = 0;
    it->lba = 0;
    return 0;
}

/* Step to the folder's next sector. 0 = it->lba is set, 1 = the folder
 * has no more sectors, negative = error. */
static int dir_next(struct dir_iter *it)
{
    if (it->dir == 0) {
        if (it->sec >= fs.root_sectors)
            return 1;
        it->lba = fs.root_start + it->sec++;
        return 0;
    }
    if (it->sec == fs.spc) {
        uint16_t next;
        int r = fat_next(it->clus, &next);
        if (r)
            return r;
        if (next == 0)
            return 1;
        if (++it->hops >= fs.clusters)
            return FAT16_ERR_CORRUPT;
        it->clus = next;
        it->sec = 0;
    }
    it->lba = clus_lba(it->clus) + it->sec++;
    return 0;
}

/* Is this entry something a listing should show? */
static int ent_visible(const uint8_t *e)
{
    if (e[0] == 0xE5 || e[0] == '.')             /* deleted, "." or ".." */
        return 0;
    if ((e[E_ATTR] & ATTR_LFN) == ATTR_LFN)      /* long-name piece */
        return 0;
    if (e[E_ATTR] & ATTR_VOLUME)                 /* the disk's label */
        return 0;
    return 1;
}

/* Where an entry was found, plus a copy of it. */
struct found {
    uint32_t parent;       /* folder it is in (first cluster, 0 = root) */
    uint8_t  name[11];
    uint32_t lba;          /* sector holding the entry */
    uint32_t idx;          /* which of the 16 entries in that sector */
    uint8_t  ent[ENT_SIZE];
};

/* Look for name11 in a folder. */
static int dir_find(uint32_t dir, const uint8_t name[11], struct found *f)
{
    struct dir_iter it;
    int r = dir_open(&it, dir);
    if (r)
        return r;
    while ((r = dir_next(&it)) == 0) {
        if ((r = rd(it.lba, dir_buf)) != 0)
            return r;
        for (uint32_t i = 0; i < ENTS_PER_SEC; i++) {
            const uint8_t *e = dir_buf + i * ENT_SIZE;
            if (e[0] == 0)
                return FAT16_ERR_NOENT;          /* end-of-folder mark */
            if (!ent_visible(e))
                continue;
            if (memcmp(e, name, 11) == 0) {
                f->lba = it.lba;
                f->idx = i;
                memcpy(f->ent, e, ENT_SIZE);
                return 0;
            }
        }
    }
    return r < 0 ? r : FAT16_ERR_NOENT;
}

/* Fill in the caller's view of an entry. */
static void fill_dirent(const uint8_t *e, struct fat16_dirent *out)
{
    from_name11(e, out->name);
    out->is_dir = (e[E_ATTR] & ATTR_DIR) ? 1 : 0;
    out->size = out->is_dir ? 0 : rd32(e + E_SIZE);
}

/*
 * Find a free slot in a folder for a new entry. A sub-folder that is full
 * gets one more (zeroed) cluster; the root folder cannot grow.
 */
static int dir_alloc_slot(uint32_t dir, uint32_t *lba, uint32_t *idx)
{
    struct dir_iter it;
    int found = 0, was_end = 0;
    int r = dir_open(&it, dir);
    if (r)
        return r;

    while ((r = dir_next(&it)) == 0) {
        if ((r = rd(it.lba, dir_buf)) != 0)
            return r;
        for (uint32_t i = 0; i < ENTS_PER_SEC; i++) {
            uint8_t *e = dir_buf + i * ENT_SIZE;
            if (found) {
                /* We took the end-of-folder mark. The entry after it must
                 * become the new end mark, whatever was in it. */
                if (e[0] != 0) {
                    e[0] = 0;
                    if ((r = wr(it.lba, dir_buf)) != 0)
                        return r;
                }
                return 0;
            }
            if (e[0] == 0xE5 || e[0] == 0) {
                *lba = it.lba;
                *idx = i;
                if (e[0] == 0xE5)
                    return 0;
                found = was_end = 1;
            }
        }
    }
    if (r < 0)
        return r;
    if (found)
        return 0;
    (void)was_end;

    if (dir == 0)
        return FAT16_ERR_NOSPACE;                /* root folder is full */

    /* Grow the folder: new cluster, filled with zeros, then linked on. */
    uint16_t nc;
    if ((r = alloc_cluster(&nc)) != 0)
        return r;
    memset(dir_buf, 0, SECTOR);
    for (uint32_t s = 0; s < fs.spc; s++)
        if ((r = wr(clus_lba(nc) + s, dir_buf)) != 0)
            return r;
    if ((r = fat_set(it.clus, nc)) != 0)
        return r;
    *lba = clus_lba(nc);
    *idx = 0;
    return 0;
}

/* ---- paths ------------------------------------------------------------ */

/*
 * Follow a path. Results:
 *   0                 found; *f describes the entry
 *   1                 the path is "/", the root folder (no entry exists)
 *   FAT16_ERR_NOENT   the last part does not exist, but its folder does:
 *                     f->parent and f->name are filled in (create uses it)
 *   other negatives   errors
 */
static int lookup(const char *path, struct found *f)
{
    if (!path || path[0] != '/')
        return FAT16_ERR_NAME;
    if (strnlen(path, PATH_MAX_LEN) >= PATH_MAX_LEN)
        return FAT16_ERR_NAME;
    if (path[1] == 0)
        return 1;

    const char *p = path + 1;
    uint32_t dir = 0;
    for (;;) {
        uint32_t len = 0;
        while (p[len] && p[len] != '/')
            len++;
        int last = (p[len] == 0);

        int r = to_name11(p, len, f->name);
        if (r)
            return r;
        f->parent = dir;
        r = dir_find(dir, f->name, f);
        if (r)
            return r;
        if (last)
            return 0;

        /* More path follows, so this part must be a folder. */
        if (!(f->ent[E_ATTR] & ATTR_DIR))
            return FAT16_ERR_NOTDIR;
        uint32_t c = rd16(f->ent + E_CLUS);
        if (!clus_ok(c))
            return FAT16_ERR_CORRUPT;
        dir = c;
        p += len + 1;
    }
}

/* For create: 0 = the folder exists and the name is free (f->parent and
 * f->name are filled in), FAT16_ERR_EXISTS = the name is taken, other
 * negatives = errors (FAT16_ERR_NOENT = a folder on the way is missing). */
static int lookup_for_create(const char *path, struct found *f)
{
    /* The parent must exist: check by looking up everything before the
     * last "/". */
    const char *slash = strrchr(path ? path : "", '/');
    if (!slash)
        return FAT16_ERR_NAME;
    if (slash != path) {
        char parent[PATH_MAX_LEN];
        uint32_t n = (uint32_t)(slash - path);
        if (n >= PATH_MAX_LEN)
            return FAT16_ERR_NAME;
        memcpy(parent, path, n);
        parent[n] = 0;
        struct found pf;
        int r = lookup(parent, &pf);
        if (r < 0)
            return r;
        if (!(pf.ent[E_ATTR] & ATTR_DIR))
            return FAT16_ERR_NOTDIR;
    }
    /* The folder is there. Now the name itself must NOT be. */
    int r = lookup(path, f);
    if (r == 0 || r == 1)
        return FAT16_ERR_EXISTS;
    return r == FAT16_ERR_NOENT ? 0 : r;
}

/* Write a changed copy of an entry back to its place in the folder. */
static int update_entry(const struct found *f)
{
    int r = rd(f->lba, dir_buf);
    if (r)
        return r;
    memcpy(dir_buf + f->idx * ENT_SIZE, f->ent, ENT_SIZE);
    return wr(f->lba, dir_buf);
}

/* ---- mount ------------------------------------------------------------ */

int fat16_mount(int drive)
{
    fs.mounted = 0;
    fat_buf_valid = 0;

    uint32_t disk = ata_drive_sectors(drive);
    if (disk == 0)
        return FAT16_ERR_NOFS;
    if (ata_read_sectors(drive, 0, 1, data_buf) != 0)
        return FAT16_ERR_IO;

    const uint8_t *b = data_buf;
    if (b[510] != 0x55 || b[511] != 0xAA)
        return FAT16_ERR_NOFS;

    uint32_t bps      = rd16(b + 11);    /* bytes per sector */
    uint32_t spc      = b[13];           /* sectors per cluster */
    uint32_t reserved = rd16(b + 14);    /* sectors before the first FAT */
    uint32_t nfats    = b[16];
    uint32_t root_ent = rd16(b + 17);    /* entries in the root folder */
    uint32_t total    = rd16(b + 19);
    uint32_t fat_size = rd16(b + 22);
    if (total == 0)
        total = rd32(b + 32);

    if (bps != SECTOR)
        return FAT16_ERR_NOFS;
    if (spc == 0 || spc > 128 || (spc & (spc - 1)) != 0)
        return FAT16_ERR_NOFS;
    if (reserved == 0 || nfats == 0 || nfats > 2 || fat_size == 0)
        return FAT16_ERR_NOFS;
    if (root_ent == 0 || root_ent % ENTS_PER_SEC != 0)
        return FAT16_ERR_NOFS;
    if (total == 0 || total > disk)
        return FAT16_ERR_NOFS;

    /* Do the parts fit, one after another? Each step takes its size away
     * from what is left, so nothing can wrap around. */
    uint32_t root_sectors = root_ent / ENTS_PER_SEC;
    uint32_t left = total;
    if (reserved >= left)
        return FAT16_ERR_NOFS;
    left -= reserved;
    if (nfats * fat_size >= left)               /* at most 2 * 65535 */
        return FAT16_ERR_NOFS;
    left -= nfats * fat_size;
    if (root_sectors >= left)
        return FAT16_ERR_NOFS;
    left -= root_sectors;

    /* The number of clusters is what MAKES a disk FAT16 (not FAT12/32). */
    uint32_t clusters = left / spc;
    if (clusters < 4085 || clusters >= 65525)
        return FAT16_ERR_NOFS;
    /* Each FAT must have room for a number for every cluster (+2,
     * because the numbering starts at 2). */
    if (fat_size < (clusters + 2 + (SECTOR / 2) - 1) / (SECTOR / 2))
        return FAT16_ERR_NOFS;

    fs.drive = drive;
    fs.total = total;
    fs.spc = spc;
    fs.cluster_bytes = spc * SECTOR;
    fs.nfats = nfats;
    fs.fat_start = reserved;
    fs.fat_size = fat_size;
    fs.root_start = reserved + nfats * fat_size;
    fs.root_sectors = root_sectors;
    fs.data_start = fs.root_start + root_sectors;
    fs.clusters = clusters;
    fs.next_free = 0;
    fs.mounted = 1;

    kprintf("FAT16: drive %d mounted: %u clusters of %u bytes, %u FAT copies, "
            "%u root entries.\n",
            drive, clusters, fs.cluster_bytes, nfats, root_ent);
    return 0;
}

int fat16_is_mounted(void)
{
    return fs.mounted;
}

/* ---- reading ---------------------------------------------------------- */

int fat16_stat(const char *path, struct fat16_dirent *out)
{
    struct found f;
    if (!fs.mounted)
        return FAT16_ERR_NOFS;
    if (!out)
        return FAT16_ERR_NAME;
    int r = lookup(path, &f);
    if (r < 0)
        return r;
    if (r == 1) {
        out->name[0] = '/';
        out->name[1] = 0;
        out->is_dir = 1;
        out->size = 0;
        return 0;
    }
    fill_dirent(f.ent, out);
    return 0;
}

int fat16_readdir(const char *dir_path, uint32_t index, struct fat16_dirent *out)
{
    struct found f;
    uint32_t dir = 0;

    if (!fs.mounted)
        return FAT16_ERR_NOFS;
    if (!out)
        return FAT16_ERR_NAME;
    int r = lookup(dir_path, &f);
    if (r < 0)
        return r;
    if (r == 0) {
        if (!(f.ent[E_ATTR] & ATTR_DIR))
            return FAT16_ERR_NOTDIR;
        dir = rd16(f.ent + E_CLUS);
        if (!clus_ok(dir))
            return FAT16_ERR_CORRUPT;
    }

    struct dir_iter it;
    uint32_t seen = 0;
    if ((r = dir_open(&it, dir)) != 0)
        return r;
    while ((r = dir_next(&it)) == 0) {
        if ((r = rd(it.lba, dir_buf)) != 0)
            return r;
        for (uint32_t i = 0; i < ENTS_PER_SEC; i++) {
            const uint8_t *e = dir_buf + i * ENT_SIZE;
            if (e[0] == 0)
                return FAT16_ERR_NOENT;
            if (!ent_visible(e))
                continue;
            if (seen == index) {
                fill_dirent(e, out);
                return 0;
            }
            seen++;
        }
    }
    return r < 0 ? r : FAT16_ERR_NOENT;
}

int fat16_read(const char *path, uint32_t offset, void *buf, uint32_t len)
{
    struct found f;
    uint8_t *dst = buf;

    if (!fs.mounted)
        return FAT16_ERR_NOFS;
    if (!buf && len)
        return FAT16_ERR_RANGE;
    int r = lookup(path, &f);
    if (r < 0)
        return r;
    if (r == 1 || (f.ent[E_ATTR] & ATTR_DIR))
        return FAT16_ERR_ISDIR;

    uint32_t size = rd32(f.ent + E_SIZE);
    if (offset >= size)
        return 0;
    if (len > size - offset)
        len = size - offset;
    if (len > 0x7FFFFFFFu)
        len = 0x7FFFFFFFu;
    if (len == 0)
        return 0;

    /* Walk to the cluster that holds "offset". A file cannot have more
     * clusters than the disk has, so a bigger number is a lie. */
    uint32_t skip = offset / fs.cluster_bytes;
    uint32_t in_clus = offset % fs.cluster_bytes;
    uint32_t clus = rd16(f.ent + E_CLUS);
    if (skip >= fs.clusters || !clus_ok(clus))
        return FAT16_ERR_CORRUPT;
    uint32_t hops = 0;
    for (; hops < skip; hops++) {
        uint16_t next;
        if ((r = fat_next(clus, &next)) != 0)
            return r;
        if (next == 0)
            return FAT16_ERR_CORRUPT;   /* chain shorter than the size says */
        clus = next;
    }

    uint32_t done = 0;
    while (done < len) {
        uint32_t so = in_clus % SECTOR;
        uint32_t n = SECTOR - so;
        if (n > len - done)
            n = len - done;
        uint32_t lba = clus_lba(clus) + in_clus / SECTOR;

        if (n == SECTOR) {
            if ((r = rd(lba, dst + done)) != 0)
                return r;
        } else {
            if ((r = rd(lba, data_buf)) != 0)
                return r;
            memcpy(dst + done, data_buf + so, n);
        }
        done += n;
        in_clus += n;

        if (in_clus == fs.cluster_bytes && done < len) {
            uint16_t next;
            if ((r = fat_next(clus, &next)) != 0)
                return r;
            if (next == 0 || ++hops >= fs.clusters)
                return FAT16_ERR_CORRUPT;
            clus = next;
            in_clus = 0;
        }
    }
    return (int)done;
}

/* ---- writing ---------------------------------------------------------- */

int fat16_create(const char *path)
{
    struct found f;
    uint32_t lba, idx;

    if (!fs.mounted)
        return FAT16_ERR_NOFS;
    int r = lookup_for_create(path, &f);
    if (r)
        return r;

    if ((r = dir_alloc_slot(f.parent, &lba, &idx)) != 0)
        return r;

    memset(f.ent, 0, ENT_SIZE);
    memcpy(f.ent + E_NAME, f.name, 11);
    f.ent[E_ATTR] = ATTR_ARCHIVE;
    /* No clock yet: every new file is dated 16 Nov 2026, 00:00. */
    wr16(f.ent + E_DATE, (uint16_t)(((2026 - 1980) << 9) | (11 << 5) | 16));
    f.lba = lba;
    f.idx = idx;
    return update_entry(&f);
}

int fat16_write(const char *path, uint32_t offset, const void *buf, uint32_t len)
{
    struct found f;
    const uint8_t *src = buf;

    if (!fs.mounted)
        return FAT16_ERR_NOFS;
    if (!buf && len)
        return FAT16_ERR_RANGE;
    int r = lookup(path, &f);
    if (r < 0)
        return r;
    if (r == 1 || (f.ent[E_ATTR] & ATTR_DIR))
        return FAT16_ERR_ISDIR;

    uint32_t size = rd32(f.ent + E_SIZE);
    uint32_t first = rd16(f.ent + E_CLUS);
    if (offset > size)
        return FAT16_ERR_RANGE;                 /* would leave a hole */
    if (len > 0x7FFFFFFFu || len > 0xFFFFFFFFu - offset)
        return FAT16_ERR_RANGE;                 /* file would pass 4 GiB */
    if (len == 0)
        return 0;
    if (first != 0 && !clus_ok(first))
        return FAT16_ERR_CORRUPT;
    if (offset / fs.cluster_bytes >= fs.clusters)
        return FAT16_ERR_NOSPACE;

    /*
     * Walk the chain from the start. "k" counts which cluster of the file
     * we stand on. Where the chain has ended and we still have bytes to
     * place, a new cluster is taken and linked on.
     */
    uint32_t cur = first, prev = 0, k = 0;
    uint32_t pos = offset, done = 0;
    int err = 0;

    for (;;) {
        if (cur == 0) {
            uint16_t nc;
            if ((err = alloc_cluster(&nc)) != 0)
                break;
            if (prev) {
                if ((err = fat_set(prev, nc)) != 0)
                    break;
            } else {
                first = nc;
            }
            cur = nc;
        }

        while (done < len && pos / fs.cluster_bytes == k) {
            uint32_t in_clus = pos % fs.cluster_bytes;
            uint32_t so = in_clus % SECTOR;
            uint32_t n = SECTOR - so;
            if (n > len - done)
                n = len - done;
            uint32_t lba = clus_lba(cur) + in_clus / SECTOR;

            if (n == SECTOR) {
                err = wr(lba, src + done);
            } else {
                /* Part of a sector: read it, change our bytes, write it. */
                if ((err = rd(lba, data_buf)) == 0) {
                    memcpy(data_buf + so, src + done, n);
                    err = wr(lba, data_buf);
                }
            }
            if (err)
                break;
            done += n;
            pos += n;
        }
        if (err || done == len)
            break;

        uint16_t next;
        if ((err = fat_next(cur, &next)) != 0)
            break;
        prev = cur;
        cur = next;
        if (++k >= fs.clusters) {
            err = FAT16_ERR_CORRUPT;
            break;
        }
    }

    /* Record what really happened in the folder entry, even after an
     * error part-way: the first cluster and the (maybe bigger) size. */
    uint32_t new_size = size;
    if (done > 0 && offset + done > size)
        new_size = offset + done;
    if (new_size != size || first != rd16(f.ent + E_CLUS)) {
        wr16(f.ent + E_CLUS, (uint16_t)first);
        wr32(f.ent + E_SIZE, new_size);
        f.ent[E_ATTR] |= ATTR_ARCHIVE;
        r = update_entry(&f);
        if (r)
            return r;
    }
    return done > 0 ? (int)done : err;
}

int fat16_truncate(const char *path)
{
    struct found f;

    if (!fs.mounted)
        return FAT16_ERR_NOFS;
    int r = lookup(path, &f);
    if (r < 0)
        return r;
    if (r == 1 || (f.ent[E_ATTR] & ATTR_DIR))
        return FAT16_ERR_ISDIR;

    uint32_t first = rd16(f.ent + E_CLUS);
    if (first != 0 && !clus_ok(first))
        return FAT16_ERR_CORRUPT;

    /* Entry first, clusters second: if we are stopped in between, the
     * worst left behind is unused clusters, never a file pointing at
     * clusters that are marked free. */
    wr16(f.ent + E_CLUS, 0);
    wr32(f.ent + E_SIZE, 0);
    if ((r = update_entry(&f)) != 0)
        return r;
    return first ? free_chain(first) : 0;
}

int fat16_delete(const char *path)
{
    struct found f;

    if (!fs.mounted)
        return FAT16_ERR_NOFS;
    int r = lookup(path, &f);
    if (r < 0)
        return r;
    if (r == 1 || (f.ent[E_ATTR] & ATTR_DIR))
        return FAT16_ERR_ISDIR;

    uint32_t first = rd16(f.ent + E_CLUS);
    if (first != 0 && !clus_ok(first))
        return FAT16_ERR_CORRUPT;

    f.ent[0] = 0xE5;                            /* the "deleted" mark */
    if ((r = update_entry(&f)) != 0)
        return r;
    return first ? free_chain(first) : 0;
}
