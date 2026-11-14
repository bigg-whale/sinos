/*
 * ramfs.c: reads files out of a tar archive that sits in RAM.
 *
 * What is a tar archive?
 *   "Tar" (tape archive) is one of the oldest and simplest ways to bundle
 *   many files into one. The one-file result is just a row of 512-byte
 *   blocks:
 *
 *     +--------+------------------+--------+------------------+-----+--------+--------+
 *     | header | file data        | header | file data        | ... | zero   | zero   |
 *     | 512 B  | padded up to a   | 512 B  | padded up to a   |     | block  | block  |
 *     |        | multiple of 512  |        |                  |     | 512 B  | 512 B  |
 *     +--------+------------------+--------+------------------+-----+--------+--------+
 *
 *   Real-world picture: a stack of parcels on a conveyor belt. Each
 *   parcel has a label (the header: name, size, type) stuck on the front,
 *   then the goods (the data), and the box is padded so every parcel
 *   takes a whole number of 512-byte slots. Two empty slots mean "end of
 *   belt".
 *
 *   The header (we use the classic "ustar" version) has these fields at
 *   fixed byte positions:
 *
 *     offset  size  what
 *        0    100   name ("docs/about.txt")
 *      100      8   mode (permissions; we ignore it)
 *      124     12   size, written as TEXT in octal ("00000000123\0")
 *      148      8   checksum, text in octal
 *      156      1   type: '0' (or 0) = file, '5' = folder
 *      257      6   magic: "ustar" + 0
 *      345    155   prefix (for very long names: prefix + "/" + name)
 *
 *   A folder is just a header with type '5' and size 0. There is NO list
 *   of files and NO index: to find a file you must walk the headers, one
 *   after another, jumping over each one's data. That is why we walk the
 *   archive once at mount time and keep our own table.
 *
 * NEVER TRUST THE ARCHIVE.
 *   The numbers inside the archive (size above all) are just bytes
 *   somebody wrote. If we believed a size of 4 billion, our reader would
 *   run far past the end of the archive and read (or leak) whatever sits
 *   next to it in memory. This kind of mistake, believing a length field
 *   that came from outside, is one of the most common real security
 *   bugs. So every size is checked against the real size of the module
 *   before it is used.
 */

#include <stdint.h>
#include "ramfs.h"
#include "heap.h"
#include "kprintf.h"
#include "string.h"

#define TAR_BLOCK     512
#define RAMFS_MAX_NODES 128    /* more entries than this are ignored */

/* Field positions inside a 512-byte header. */
#define H_NAME     0
#define H_NAME_LEN 100
#define H_SIZE     124
#define H_SIZE_LEN 12
#define H_CHKSUM   148
#define H_CHK_LEN  8
#define H_TYPE     156
#define H_MAGIC    257
#define H_PREFIX   345
#define H_PREFIX_LEN 155

static const uint8_t *archive;        /* where the archive starts in memory */
static uint32_t       archive_size;   /* how many bytes it has */

static struct ramfs_node *nodes;      /* the table we build (kmalloc'ed) */
static uint32_t           node_count;

/* The root folder has no header in the archive, so it gets a built-in
 * node. */
static const struct ramfs_node root_node = { "/", 0, 1, 0 };

/* ---- parsing helpers ------------------------------------------------ */

/* Is this whole 512-byte block zero? (Two of them end the archive.) */
static int block_is_zero(const uint8_t *b)
{
    for (uint32_t i = 0; i < TAR_BLOCK; i++)
        if (b[i])
            return 0;
    return 1;
}

/*
 * Read a number written as octal TEXT, like tar does: "0000644" means
 * 6*64 + 4*8 + 4. Fields may start with spaces and end with a 0 byte or a
 * space. Returns 0 and fills *out on success; -1 if the field holds
 * anything else (so a damaged header is refused, not guessed at).
 * The value is kept in 64 bits and capped, so a field of "77777777777"
 * can never wrap around to look small.
 */
static int parse_octal(const uint8_t *field, uint32_t len, uint64_t *out)
{
    uint32_t i = 0;
    uint64_t value = 0;
    int digits = 0;

    while (i < len && field[i] == ' ')
        i++;
    for (; i < len && field[i] >= '0' && field[i] <= '7'; i++) {
        value = value * 8 + (uint64_t)(field[i] - '0');
        digits++;
    }
    /* What is left must be padding: spaces or 0 bytes only. */
    for (; i < len; i++)
        if (field[i] != ' ' && field[i] != 0)
            return -1;
    if (digits == 0)
        return -1;
    *out = value;
    return 0;
}

/*
 * The checksum rule: add up all 512 bytes of the header, pretending the
 * checksum field itself (8 bytes) is filled with spaces. The result must
 * equal the number stored in that field. It catches headers that are
 * damaged or are not headers at all.
 */
static int checksum_ok(const uint8_t *h)
{
    uint64_t stored;
    if (parse_octal(h + H_CHKSUM, H_CHK_LEN, &stored) != 0)
        return 0;

    uint32_t sum = 0;
    for (uint32_t i = 0; i < TAR_BLOCK; i++) {
        if (i >= H_CHKSUM && i < H_CHKSUM + H_CHK_LEN)
            sum += ' ';
        else
            sum += h[i];
    }
    return sum == stored;
}

/*
 * Turn the name in the header into one of OUR paths: always starts with
 * "/", no "./" at the front, no "/" at the end, at most VFS_MAX_PATH - 1
 * characters. "docs/" -> "/docs", "./readme.txt" -> "/readme.txt".
 * Returns 0 on success, -1 if the name is empty, too long, or contains a
 * ".." part (we never want an entry to point outside its folder).
 */
static int make_path(const uint8_t *h, char *out)
{
    char raw[H_PREFIX_LEN + 1 + H_NAME_LEN + 1];
    uint32_t n = 0;

    /* Names live in fixed-size fields that may not end with a 0 byte, so
     * we only look at the allowed number of bytes (strnlen), never run on
     * until we find a 0. */
    uint32_t plen = (uint32_t)strnlen((const char *)h + H_PREFIX, H_PREFIX_LEN);
    uint32_t nlen = (uint32_t)strnlen((const char *)h + H_NAME, H_NAME_LEN);

    if (plen > 0) {
        memcpy(raw, h + H_PREFIX, plen);
        n = plen;
        raw[n++] = '/';
    }
    memcpy(raw + n, h + H_NAME, nlen);
    n += nlen;
    raw[n] = 0;

    /* Skip any leading "./" and "/". */
    const char *p = raw;
    for (;;) {
        if (p[0] == '.' && p[1] == '/')
            p += 2;
        else if (p[0] == '/')
            p++;
        else
            break;
    }

    /* Copy, with a "/" at the front. */
    uint32_t len = (uint32_t)strlen(p);
    while (len > 0 && p[len - 1] == '/')       /* drop trailing "/" */
        len--;
    if (len == 0 || len + 1 >= VFS_MAX_PATH)
        return -1;

    out[0] = '/';
    memcpy(out + 1, p, len);
    out[len + 1] = 0;

    /* Refuse a ".." folder name anywhere in the path. */
    for (uint32_t i = 1; out[i]; ) {
        uint32_t j = i;
        while (out[j] && out[j] != '/')
            j++;
        if (j - i == 2 && out[i] == '.' && out[i + 1] == '.')
            return -1;
        i = out[j] ? j + 1 : j;
    }
    return 0;
}

/*
 * Walk the whole archive. When "fill" is 0 we only COUNT the usable
 * entries. When it is 1 we also write them into nodes[]. Running the same
 * code twice guarantees the count and the fill agree.
 * Returns how many entries were usable.
 */
static uint32_t walk(int fill)
{
    uint32_t count = 0;
    uint64_t off = 0;                  /* where the next header starts */

    /* A header needs a full 512 bytes inside the archive. */
    while (off + TAR_BLOCK <= archive_size) {
        const uint8_t *h = archive + off;

        if (block_is_zero(h))
            break;                     /* end-of-archive marker */

        if (memcmp(h + H_MAGIC, "ustar", 5) != 0) {
            if (fill)
                kprintf("ramfs: no ustar magic at offset %u, stopping.\n",
                        (uint32_t)off);
            break;
        }
        if (!checksum_ok(h)) {
            if (fill)
                kprintf("ramfs: bad header checksum at offset %u, stopping.\n",
                        (uint32_t)off);
            break;
        }

        uint64_t size;
        if (parse_octal(h + H_SIZE, H_SIZE_LEN, &size) != 0) {
            if (fill)
                kprintf("ramfs: unreadable size at offset %u, stopping.\n",
                        (uint32_t)off);
            break;
        }

        /* The data (padded to whole blocks) follows the header. It must
         * fit inside the archive, or the header is lying. */
        uint64_t data_off = off + TAR_BLOCK;
        uint64_t padded   = (size + TAR_BLOCK - 1) / TAR_BLOCK * TAR_BLOCK;
        if (data_off + size > archive_size) {
            if (fill)
                kprintf("ramfs: entry at offset %u claims %u bytes, more than "
                        "the archive holds, stopping.\n",
                        (uint32_t)off, (uint32_t)size);
            break;
        }

        char type = (char)h[H_TYPE];
        int is_file = (type == '0' || type == 0);
        int is_dir  = (type == '5');

        char path[VFS_MAX_PATH];
        if ((is_file || is_dir) && make_path(h, path) == 0 &&
            count < RAMFS_MAX_NODES) {
            if (fill) {
                struct ramfs_node *n = &nodes[count];
                strncpy(n->path, path, VFS_MAX_PATH);
                n->is_dir = is_dir;
                n->size   = is_dir ? 0 : (uint32_t)size;
                n->data   = archive + data_off;
            }
            count++;
        }
        /* Other types (links, extended headers) are skipped, but we
         * still jump over their data. */

        off = data_off + padded;
    }
    return count;
}

/* ---- the public functions ------------------------------------------- */

int ramfs_mount(const void *base, uint32_t size)
{
    if (!base || size < TAR_BLOCK)
        return -1;

    archive      = base;
    archive_size = size;

    uint32_t count = walk(0);
    if (count == 0) {
        kprintf("ramfs: the archive holds no usable files.\n");
        return -1;
    }

    nodes = kmalloc(count * (uint32_t)sizeof(struct ramfs_node));
    if (!nodes)
        return -1;
    node_count = walk(1);
    return 0;
}

const struct ramfs_node *ramfs_lookup(const char *path)
{
    if (strcmp(path, "/") == 0)
        return &root_node;
    for (uint32_t i = 0; i < node_count; i++)
        if (strcmp(nodes[i].path, path) == 0)
            return &nodes[i];
    return 0;
}

uint32_t ramfs_read(const struct ramfs_node *node, uint32_t offset,
                    void *buf, uint32_t len)
{
    if (node->is_dir || offset >= node->size)
        return 0;
    uint32_t left = node->size - offset;
    if (len > left)
        len = left;
    memcpy(buf, node->data + offset, len);
    return len;
}

/*
 * Is "path" directly inside the folder "dir"? "/docs/about.txt" is in
 * "/docs", but "/docs/a/b.txt" is not (it is in "/docs/a"). Method: the
 * path must start with the folder's path plus "/", and what remains must
 * have no more "/" in it.
 */
static int is_child_of(const char *dir, const char *path)
{
    size_t dlen = strlen(dir);
    const char *rest;

    if (dlen == 1)                       /* the root: "/" */
        rest = path + 1;
    else {
        if (strncmp(path, dir, dlen) != 0 || path[dlen] != '/')
            return 0;
        rest = path + dlen + 1;
    }
    return *rest != 0 && strchr(rest, '/') == 0;
}

const struct ramfs_node *ramfs_child(const char *dir, uint32_t index)
{
    uint32_t seen = 0;
    for (uint32_t i = 0; i < node_count; i++) {
        if (is_child_of(dir, nodes[i].path)) {
            if (seen == index)
                return &nodes[i];
            seen++;
        }
    }
    return 0;
}
