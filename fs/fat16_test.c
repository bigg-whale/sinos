/*
 * fat16_test.c: the boot self-test for the data disk (ATA + FAT16).
 *
 * Built into every kernel, but it only does something with:
 *     make DISK_TEST=1 log        (or log-own)
 *
 * It expects the disk that the Makefile builds (build/sinos-data.img):
 *     /HELLO.TXT      "Hello from the SinOS data disk!\n"
 *     /BIG.TXT        10000 bytes, byte i = 'A' + (i % 26)
 *     /DELME.TXT      "delete me\n"
 *     /DOCS/NOTE.TXT  "A note inside a folder.\n"
 *
 * It can run TWICE on the same disk. The first boot creates /NEW.TXT and
 * deletes /DELME.TXT. The second boot finds /NEW.TXT already there and
 * checks that its bytes survived the reboot.
 */

#include <stdint.h>
#include "fat16.h"
#include "heap.h"
#include "kprintf.h"
#include "string.h"

#ifdef DISK_TEST

#define NEW_SIZE 9000u          /* more than one cluster, not a round number */

static int failed;

static void check(int ok, const char *what)
{
    kprintf("DISK TEST: %s (%s)\n", what, ok ? "OK" : "FAIL");
    if (!ok)
        failed++;
}

/* The byte that belongs at position i of /NEW.TXT. */
static uint8_t new_byte(uint32_t i)
{
    return (uint8_t)('a' + (i % 23));
}

static void list(const char *dir)
{
    struct fat16_dirent e;
    kprintf("DISK TEST: listing %s\n", dir);
    for (uint32_t i = 0; fat16_readdir(dir, i, &e) == 0; i++) {
        if (e.is_dir)
            kprintf("  dir   %s\n", e.name);
        else
            kprintf("  file  %u bytes  %s\n", e.size, e.name);
    }
}

static int new_txt_matches(uint8_t *buf)
{
    memset(buf, 0, NEW_SIZE + 16);
    /* Ask for more than the file has: must give exactly NEW_SIZE. */
    if (fat16_read("/NEW.TXT", 0, buf, NEW_SIZE + 16) != (int)NEW_SIZE)
        return 0;
    for (uint32_t i = 0; i < NEW_SIZE; i++)
        if (buf[i] != new_byte(i))
            return 0;
    return 1;
}

int fat16_selftest(void)
{
    static const char hello[] = "Hello from the SinOS data disk!\n";
    static const char note[]  = "A note inside a folder.\n";
    struct fat16_dirent e;
    char small[64];
    int n;

    failed = 0;
    kprintf("\nDISK TEST: start\n");
    if (!fat16_is_mounted()) {
        check(0, "a FAT16 disk is mounted");
        kprintf("DISK TEST: 1 FAILED\n");
        return 1;
    }

    uint8_t *buf = kmalloc(10016);
    if (!buf)
        panic("DISK TEST: out of memory.");

    /* ---- reading what the Makefile put there ---- */
    list("/");
    list("/DOCS");

    n = fat16_read("/HELLO.TXT", 0, small, sizeof small);
    check(n == 32 && memcmp(small, hello, 32) == 0,
          "/HELLO.TXT has the 32 bytes the Makefile wrote");

    n = fat16_read("/hello.txt", 6, small, 4);
    check(n == 4 && memcmp(small, "from", 4) == 0,
          "lower-case path and an offset: 4 bytes at 6 are \"from\"");

    n = fat16_read("/BIG.TXT", 0, buf, 10016);
    int big_ok = (n == 10000);
    for (uint32_t i = 0; big_ok && i < 10000; i++)
        if (buf[i] != 'A' + (i % 26))
            big_ok = 0;
    check(big_ok, "/BIG.TXT: 10000 bytes over several clusters, all correct");

    n = fat16_read("/BIG.TXT", 4090, small, 20);     /* crosses a cluster edge */
    int edge_ok = (n == 20);
    for (uint32_t i = 0; edge_ok && i < 20; i++)
        if ((uint8_t)small[i] != (uint8_t)('A' + ((4090 + i) % 26)))
            edge_ok = 0;
    check(edge_ok, "/BIG.TXT: 20 bytes read across a cluster border");

    n = fat16_read("/DOCS/NOTE.TXT", 0, small, sizeof small);
    check(n == 24 && memcmp(small, note, 24) == 0,
          "/DOCS/NOTE.TXT inside a folder reads correctly");

    check(fat16_stat("/DOCS", &e) == 0 && e.is_dir,
          "stat /DOCS says it is a folder");
    check(fat16_stat("/BIG.TXT", &e) == 0 && !e.is_dir && e.size == 10000,
          "stat /BIG.TXT says file, 10000 bytes");

    /* ---- things that must be refused ---- */
    check(fat16_read("/NOPE.TXT", 0, small, 4) == FAT16_ERR_NOENT,
          "reading a file that is not there gives NOENT");
    check(fat16_read("/DOCS", 0, small, 4) == FAT16_ERR_ISDIR,
          "reading a folder as a file gives ISDIR");
    check(fat16_read("/HELLO.TXT/X", 0, small, 4) == FAT16_ERR_NOTDIR,
          "a path through a file gives NOTDIR");
    check(fat16_stat("/toolongname.txt", &e) == FAT16_ERR_NAME &&
          fat16_stat("HELLO.TXT", &e) == FAT16_ERR_NAME &&
          fat16_stat("/DOCS/../HELLO.TXT", &e) == FAT16_ERR_NAME,
          "bad names (too long, no leading /, ..) give NAME");
    check(fat16_create("/HELLO.TXT") == FAT16_ERR_EXISTS,
          "creating a file that exists gives EXISTS");
    check(fat16_create("/NODIR/A.TXT") == FAT16_ERR_NOENT,
          "creating a file in a missing folder gives NOENT");
    check(fat16_delete("/DOCS") == FAT16_ERR_ISDIR,
          "deleting a folder is refused");
    check(fat16_write("/HELLO.TXT", 33, "x", 1) == FAT16_ERR_RANGE,
          "writing past the end (leaving a hole) gives RANGE");

    /* ---- /NEW.TXT: created on the first boot, checked on the second ---- */
    if (fat16_stat("/NEW.TXT", &e) == 0) {
        kprintf("DISK TEST: /NEW.TXT is already on the disk: this is a "
                "boot AFTER the one that wrote it.\n");
        check(e.size == NEW_SIZE && new_txt_matches(buf),
              "PERSIST: /NEW.TXT survived the reboot, all 9000 bytes correct");
    } else {
        kprintf("DISK TEST: /NEW.TXT is not on the disk yet: first boot.\n");
        check(fat16_create("/NEW.TXT") == 0, "create /NEW.TXT");
        check(fat16_stat("/NEW.TXT", &e) == 0 && e.size == 0,
              "the new file exists and is empty");

        for (uint32_t i = 0; i < NEW_SIZE; i++)
            buf[i] = new_byte(i);
        /* Two writes: the second one appends, starting in the middle of a
         * sector and of a cluster. */
        check(fat16_write("/NEW.TXT", 0, buf, 5000) == 5000,
              "write the first 5000 bytes (more than one cluster)");
        check(fat16_write("/NEW.TXT", 5000, buf + 5000, NEW_SIZE - 5000)
                  == (int)(NEW_SIZE - 5000),
              "append the other 4000 bytes");
        check(fat16_stat("/NEW.TXT", &e) == 0 && e.size == NEW_SIZE,
              "its size is now 9000");
        check(new_txt_matches(buf), "read /NEW.TXT back: all 9000 bytes correct");
    }

    /* ---- overwrite: a file in a folder, rewritten on every boot ---- */
    n = fat16_create("/DOCS/LOG.TXT");
    check(n == 0 || n == FAT16_ERR_EXISTS, "create /DOCS/LOG.TXT (or it exists)");
    check(fat16_truncate("/DOCS/LOG.TXT") == 0, "truncate it to 0 bytes");
    check(fat16_write("/DOCS/LOG.TXT", 0, "first version, the long one\n", 28) == 28,
          "write a first version (28 bytes)");
    check(fat16_truncate("/DOCS/LOG.TXT") == 0 &&
          fat16_write("/DOCS/LOG.TXT", 0, "second\n", 7) == 7,
          "replace the contents with a shorter second version");
    check(fat16_write("/DOCS/LOG.TXT", 0, "SEC", 3) == 3,
          "overwrite 3 bytes in place");
    n = fat16_read("/DOCS/LOG.TXT", 0, small, sizeof small);
    check(n == 7 && memcmp(small, "SECond\n", 7) == 0,
          "it now reads \"SECond\", 7 bytes");

    /* ---- delete a different file ---- */
    if (fat16_stat("/DELME.TXT", &e) == 0) {
        check(fat16_delete("/DELME.TXT") == 0, "delete /DELME.TXT");
    } else {
        kprintf("DISK TEST: /DELME.TXT is already gone (deleted on an "
                "earlier boot).\n");
    }
    check(fat16_stat("/DELME.TXT", &e) == FAT16_ERR_NOENT,
          "/DELME.TXT is not on the disk any more");
    check(fat16_read("/HELLO.TXT", 0, small, sizeof small) == 32 &&
          memcmp(small, hello, 32) == 0,
          "/HELLO.TXT is still intact after all the writing");

    list("/");
    list("/DOCS");
    kfree(buf);

    if (failed)
        kprintf("DISK TEST: %d FAILED\n", failed);
    else
        kprintf("DISK TEST: ALL OK\n");
    return failed;
}

#else

int fat16_selftest(void)
{
    return 0;
}

#endif
