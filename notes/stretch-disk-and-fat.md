# Stretch goal: a real disk (ATA) and the FAT16 file system (Nov 16, 2026)

## What we did

Until now every file lived in RAM, and RAM forgets everything at reboot. Now SinOS can **read and write a real (virtual) hard disk**, and files you save there **survive a reboot**. We added a disk driver (ATA), a file system (FAT16), a lock so two tasks cannot trip over each other, and three new shell commands: `write`, `append` and `rm`.

This work is on the git branch `stretch-disk` (not merged yet). The tag `stretch-bootloader-done` marks the version before this work.

## The big idea: a disk driver and a file system are two different jobs

Real-world picture: **a warehouse full of numbered pages**.

| Warehouse | SinOS |
| --- | --- |
| the numbered pages | the disk's **sectors** (512 bytes each, numbered 0, 1, 2 ...) |
| the person who walks in and fetches or puts back page number N | the **ATA driver** (`drivers/ata.c`) |
| the table of contents at the front | the **FAT** and the folder lists |
| a note at the bottom of a page: "continued on page N" | one link in the FAT chain |
| the clerk who reads the table of contents and finds your document | the **FAT16 code** (`fs/fat16.c`) |

- **ATA** is the old standard way a PC talks to a hard disk. The driver can only say "give me sector 5" or "store this in sector 5". It has no idea what a file is.
- **FAT16** is a way to arrange sectors so they make files and folders. A file is too big for one page, so it is spread over several **clusters** (a cluster is a group of sectors; ours are 2048 bytes). The **FAT** is a big table with one entry per cluster saying "the next piece of this file is cluster N" or "this is the end". Following the notes one by one is called walking the **chain**.

The driver knows sectors. The file system knows names. Keeping them apart means we could swap in a different disk or a different file system without rewriting the other one.

## The ATA driver

Files: `drivers/ata.c` and `include/ata.h`.

- It uses **PIO** (the CPU copies every byte itself, no helper chip), **LBA28** (sectors are simply numbered, with a 28-bit number), and **polling** (it asks "are you done yet?" again and again instead of waiting for an interrupt). It uses the primary bus: drive 0 is the master, drive 1 is the slave.
- The functions: `ata_init()`, `ata_drive_sectors(drive)`, `ata_read_sectors(drive, lba, count, buf)` and `ata_write_sectors(...)`. A write ends with a **cache flush** (it tells the disk "really save it now"). They return 0 for ok and a negative number for an error.

## The FAT16 code

Files: `fs/fat16.c`, `include/fat16.h` (the rules are written at the top of the header).

- Every function takes a path like `/DOCS/NOTE.TXT` and returns 0 or a byte count, or a negative `FAT16_ERR_*` error.
- The functions: `fat16_mount(drive)`, `fat16_is_mounted()`, `fat16_stat`, `fat16_readdir(dir, index, &ent)`, `fat16_read(path, offset, buf, len)`, `fat16_create`, `fat16_write(path, offset, buf, len)` (it grows the file, no holes allowed), `fat16_truncate` and `fat16_delete`.
- **Only short 8.3 names** (up to 8 letters, a dot, up to 3 letters, like `NOTE.TXT`). Lower case is accepted. Entries with long names are skipped.
- **There are no open-file handles** in FAT16. Every call gets the full path and an offset. Whoever wants "open files" has to remember the path and the bookmark. That job belongs to the VFS (next section).

## The data disk

- The file is `build/sinos-data.img`: 16 MiB, FAT16, no partition table. The Makefile builds it **only when it is missing**, so it survives reboots and rebuilds.
- `make data-reset` throws it away and builds a fresh one. `make data-fsck` checks it for damage (fsck = "file system check").
- It is the **second hard disk** (IDE index 1) on both boot paths (GRUB and our own bootloader) and in `scripts/shell-test.sh`. On the GRUB path QEMU needed `-boot d`, or the BIOS tries to boot from the data disk.
- Tools: `sudo` wanted a password, so `dosfstools` (makes and checks FAT disks) and `mtools` (reads files out of a disk image from outside) were unpacked without root into `~/opt/fattools`. The command is `scripts/setup-toolchain.sh fattools`, and the Makefile adds that folder to PATH. The normal way, `sudo bash scripts/setup-toolchain.sh packages`, also works.

## How it connects now: the VFS is the front desk

Remember the VFS from Milestone 7: the front desk that nobody goes around. Now it has two back rooms.

- A path that is exactly `/disk` or starts with `/disk/` goes to **FAT16**. The VFS cuts off the `/disk` part first, and FAT16 sees the rest in capitals: `/disk/docs/note.txt` becomes `/DOCS/NOTE.TXT`. A name like `/diskette` is **not** sent to the disk; it stays on the RAM disk.
- Everything else goes to the **RAM disk** at `/`, as before.
- `ls /` now shows a folder called `disk`. It is the door to the real disk.
- **Open files on the disk:** because FAT16 has no handles, each slot in the VFS fd table keeps a **copy of the path** and the **offset (the bookmark)**. Each `read` then calls `fat16_read(path, offset, ...)` and moves the bookmark forward.
- **The RAM disk is read-only.** Trying to write there gives `the RAM disk at / is read-only; write under /disk`.

The VFS has two new functions for this: `vfs_write_file(path, buf, len, append)` and `vfs_remove(path)`. `vfs_strerror` turns an error number into a sentence for the shell.

## The lock: one bathroom key

Files: `include/lock.h`, `kernel/lock.c`.

Picture a bathroom with **one key**. Whoever holds the key is inside. Anyone else waits outside until the key is hung back up.

**Why we need it.** Two reasons:

1. The ATA and FAT16 code use **shared sector buffers**. If two tasks use them at once, one task's data lands in the other's buffer.
2. The driver **polls**, so a disk operation takes a while. The timer now runs after interrupts are on, and it can **switch to another task in the middle** of a disk operation. So "at the same time" really can happen.

**How it works.** `mutex_lock(&m)` has to do "look at the key, then take it" without anyone sneaking in between the look and the take. On our one CPU, the only thing that can sneak in is the timer. So the function:

1. Saves the interrupt flag (is the "interrupts on" switch on?) and turns interrupts **off** for a moment.
2. If the key is free, takes it (and notes which task owns it), puts the interrupt flag **back exactly as it was**, and returns.
3. If the key is taken, puts the flag back and calls `task_yield()` (lets another task run), then tries again later.

It **restores** the old flag instead of always turning interrupts on, because the function can be called early in boot, before interrupts were ever switched on. A bare "turn on" there would be too early.

`mutex_unlock` just hangs the key back up.

**Where it is used.** `vfs.c` has one lock, `disk_lock`. Every disk path takes it: open, read, stat, readdir, write, remove. `vfs_write_file` holds it for the **whole** create, truncate and write, so nobody can see a half-written file between the steps. The boot self-test skips the lock on purpose, because it runs before the tasks exist.

## New shell commands

- `write <file> <text>`: create the file, or replace it if it exists. A newline is added at the end.
- `append <file> <text>`: add the text and a newline at the end of the file.
- `rm <file>`: delete a file.

Example: `write /disk/sin.txt hello from sinos` saves `hello from sinos\n` (17 bytes).

Limits you will bump into:

- **8.3 names only.** A name that is too long is refused.
- The shell cuts a line into **at most 8 words**. The command and the file name use two, so the text can have **at most 6 words**.
- **Extra spaces between words collapse to one.** `write a.txt hi    you` saves `hi you`.

## Files added or changed

Added: `drivers/ata.c`, `include/ata.h`, `fs/fat16.c`, `include/fat16.h`, `fs/fat16_test.c` (the self-test), `kernel/lock.c`, `include/lock.h`.

Changed: `fs/vfs.c`, `include/vfs.h` (routing, write, remove, errors), `kernel/shell.c` (`write`, `append`, `rm`), `kernel/kernel.c` (calls `ata_init()` and `fat16_mount(1)`, then the self-test, just before interrupts are switched on), `Makefile` (data disk, `data-reset`, `data-fsck`), `scripts/shell-test.sh` and `scripts/setup-toolchain.sh`.

## The boot self-test, and the bug it found

Run it with `make DISK_TEST=1 log` (GRUB path) or `make DISK_TEST=1 log-own` (own bootloader). It prints `DISK TEST: ... (OK/FAIL)` lines and `DISK TEST: ALL OK` at the end.

**Bug found by the self-test and fixed:** creating a file inside a **missing folder** was mixed up with "the name is free". The code answered "no such file" for both cases, so it tried to create the file in a folder that does not exist. Now the two cases are told apart, and `write` into a missing folder is refused.

## What was tested, and what was NOT

Tested (really run on Nov 16, 2026, QEMU without a window):

**Self-test, boot 1 (GRUB path), fresh image.** Listing of `/` and `/DOCS`. Reads compared byte for byte with what the Makefile wrote, also across a cluster border. Error cases. Create `/NEW.TXT` and write 9000 bytes in two writes (5 clusters of 2048). Read back. Truncate, rewrite and overwrite in place of `/DOCS/LOG.TXT`. Delete `/DELME.TXT`. Result: ALL OK. Then `fsck.fat -n` was clean, and `NEW.TXT` read out with mtools was identical to the expected bytes. **Boot 2 (own bootloader), same image:** `/NEW.TXT` was still there and correct, ALL OK, fsck clean again.

**Shell test (after the VFS and shell work).** First a fresh data disk (`make data-reset`). Then `make shelltest` (GRUB path) ran **40 commands**:

- `ls /` shows `disk`. `ls /disk` and `ls /disk/docs` list the files.
- `cat` of `HELLO.TXT` and `DOCS/NOTE.TXT` works. `cat` of the missing `sin.txt` is refused.
- `write sin.txt` (17 bytes), then `cat` reads it back. `append` (12 bytes), then `cat` shows both lines.
- `write` and `rm` of `tmp.txt` work. `rm` again gives "no such file or folder". `rm delme.txt` works.
- Refused as expected: `write` to `/readme.txt` (read-only), a too-long name, `cat` of a folder, `write` into a missing folder.
- All the old commands (`run hello`, the crash demos and so on) gave the same results as before.

Afterwards `make data-fsck` was clean (exit 0). mtools read `SIN.TXT` as exactly `hello from sinos\nsecond line\n` (29 bytes), and `TMP.TXT` and `DELME.TXT` were gone.

**Reboot test.** Boot 2 with `make owntest` (own bootloader, same disk): the first `cat /disk/sin.txt` showed the text from boot 1. So the file survived the reboot. The whole run matched, and fsck was clean again.

NOT tested (I want to be plain about this):

- **Two tasks really using the disk at the same time.** The lock is in, but only the shell touches the disk today, so the "wait for the key" path has never run.
- The **QEMU window** and typing these commands by hand on the keyboard. All tests were scripted.
- **Real hardware.**
- A **full disk** or a **full root folder**.
- A **sub-folder growing past one cluster**.
- **I/O errors and timeouts** from the disk.
- A **damaged or hostile disk**. The checks exist, but none was triggered.
- A disk with one FAT copy or a different cluster size.
- Text longer than one shell line.
- **Big files written from the shell.** The boot self-test wrote 9000 bytes, but the shell was only tried with short lines.

## Still left to do

- Create and delete **folders**, and **rename**.
- **Real dates.** New files all get the fixed date 16 Nov 2026.
- Writes are **slow**: the cache is flushed after every sector.
- A **crash in the middle of a write** can leave **lost clusters** (pieces marked "used" that no file owns). `fsck` can clean those.
- **Lower-case names show as upper case** (`sin.txt` is stored and listed as `SIN.TXT`).
- **User programs cannot write yet.** There is no system call for it; only the shell can.

## My own words (check-question answers)

Not answered yet. Read the note first, then answer in your own words.

1. **Why does `ls /disk` end up in a different driver than `ls /docs`?**
   _(Sin to answer)_
2. **What could go wrong without the lock if the shell and another task both wrote a file?**
   _(Sin to answer)_
3. **Why does a file survive a reboot on `/disk` but not on the RAM disk?**
   _(Sin to answer)_
