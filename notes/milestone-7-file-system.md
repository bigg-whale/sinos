# Milestone 7: File system (Nov 14, 2026)

## What we did

SinOS can now read **files**. GRUB loads a bundle of files (a **RAM disk**, also called an **initrd**) into memory before the kernel starts. The kernel finds the bundle, reads its table of contents once, and lets any code **list** the files and **open / read / close** them through one small interface (the **VFS**). At boot SinOS prints the file list and the text of `readme.txt`.

Like Milestone 6, this note is long on purpose: read it one section at a time.

## The big idea: what a file really is

A file is **a name, a size, and some bytes stored somewhere**. Nothing more. A **directory** (folder) is a special file whose content is **a list of names and where to find each one**. That is the answer to check question 1.

Real-world picture: **a library**.

| Library | SinOS |
| --- | --- |
| a book | a file |
| the shelf where the books stand | the storage (here: RAM) |
| the catalogue card: title, number of pages, shelf position | the file's name, size and position |
| a section of the library ("Science") | a directory |
| the front desk | the VFS (`fs/vfs.c`) |
| the librarian who knows this particular building's shelving | the RAM file system (`fs/ramfs.c`) |
| the library card number on your loan slip | the **fd** (file descriptor) |
| your bookmark | the **offset** |

You never search shelf by shelf. You tell the desk the title and it fetches the book.

## The RAM disk: a tar archive

We do not have a hard disk driver. So we pack all the files into **one** file on the host, and ask GRUB to copy that one file into RAM. GRUB calls such an extra file a **module** (`module /boot/initrd.tar` in `iso/boot/grub/grub.cfg`). The Makefile builds the archive from the folder `initrd/` with `tar --format=ustar`:

```
initrd/readme.txt, initrd/hello.txt, initrd/docs/about.txt  ->  build/initrd.tar
```

**Tar** is a very old, very simple format: a row of **512-byte blocks**.

```
 +----------+-------------------+----------+-------------------+-----+---------+---------+
 | header   | file data         | header   | file data         | ... | zero    | zero    |
 | 512 B    | padded to a       | 512 B    | padded to a       |     | block   | block   |
 |          | multiple of 512   |          | multiple of 512   |     | 512 B   | 512 B   |
 +----------+-------------------+----------+-------------------+-----+---------+---------+

 One 512-byte header (the "ustar" kind):

   byte   0 .. 99    name          "docs/about.txt"
   byte 100 .. 107   mode          (permissions, we ignore)
   byte 124 .. 135   size          written as TEXT in OCTAL: "00000000124"
   byte 148 .. 155   checksum      text, octal
   byte 156          type          '0' = file, '5' = directory
   byte 257 .. 262   magic         "ustar"
   byte 345 .. 499   prefix        for very long names
```

Two things to notice:

1. **A directory is a header with type `5` and size 0.** It has no data. Files inside it just have the folder name in front of theirs (`docs/about.txt`).
2. **There is no index.** To find a file you walk the headers one after another, jumping over each file's data. So `ramfs_mount` walks the archive **once** and writes down its own table (a **node** per file or folder: path, size, where the data starts). After that, reading a file is only copying bytes out of the archive's memory.

The file `build/initrd.tar` ends up 10240 bytes: the real content is about 4.5 KiB, and `tar` pads the end with zero blocks up to a 10 KiB "record".

## VFS versus ramfs (check question 2)

- **ramfs.c** knows *one storage format*: tar in RAM. It knows about headers and octal numbers.
- **vfs.c** knows *nothing about the storage*. It checks what callers hand in, keeps the table of open files, and passes the real work on through a small struct of function pointers (`struct fs_ops`).

Why bother? Because the rest of the OS (the shell in Milestone 8, system calls, the program loader) should call `vfs_open("/hello.txt")` and **never care** where the bytes live. If we later add a driver for a real disk, we write another set of `fs_ops` and **nothing above the VFS changes**. Linux and Windows do the same. Also, all the **safety checks** (bad paths, bad fd numbers) live in one place instead of being copied into every file system.

## fd and offset

`vfs_open(path)` finds the file and gives back a small number, the **fd**. It is an index into a fixed table of 16 slots (`VFS_MAX_FDS`). Each slot remembers two things: which file, and the **offset** (how many bytes were already read).

`vfs_read(fd, buf, len)` copies up to `len` bytes starting at the offset, then **moves the offset forward** by what it copied. The next read continues where the last one stopped. At the end of the file it returns **0**. `vfs_close(fd)` frees the slot. Using a closed or never-opened fd gives -1, not a crash.

`cat` in `kernel.c` reads `/readme.txt` **64 bytes at a time** to show the offset in action: the file is 370 bytes, so it takes 6 reads.

What the VFS refuses (returns -1): NULL path, empty path, a path not starting with `/` (relative), a path of 128 or more characters, a path that does not exist, opening a **directory** for reading, a bad or closed fd, a NULL buffer, and opening a 17th file while 16 are open.

## The trap: the RAM disk must be protected from the PMM

This is the most important thing in this milestone, and it would have been a **silent** bug.

GRUB puts the module in ordinary free RAM (in our run: physical `0x135000`, right after the kernel). Our **PMM** (Milestone 4) starts by reading the memory map, which says that region is *free*. So unless we say otherwise, `pmm_alloc_frame()` will, sooner or later, **hand out the frames that hold our files** as a page table, a stack or a heap page. The new owner overwrites them. Nothing crashes at that moment. The files just turn into garbage some time later, and the bug looks random.

The fix is in `pmm_init`: after freeing the usable regions, mark as used the **module list**, **each module's bytes** and **each module's name string**, just like we already do for the kernel and GRUB's report. We only do this if flag **bit 3** of the report (`MULTIBOOT_FLAG_MODS`) says the module fields are valid.

**I tested it on purpose.** I temporarily switched the reservation off. The result: the boot said `its frames are kept out of the free pool (FAIL)`, the PMM test was handed frame `0x134000` (which was part of the module), the file system could not mount, and the final fingerprint check said `CHANGED!`. With the reservation on (the real code), every module frame is protected, and the fingerprint at the end is the same as at boot.

**Second trap: paging.** `paging_init` only identity-maps the first 16 MiB (virtual = physical). A module above 16 MiB would cause a page fault when read. `kernel.c` (`map_initrd`) checks where the module is. If it is inside 16 MiB it reads it in place. If not, it maps the frames at the virtual address `0xC0000000` and reads through there. In our run GRUB put the module at `0x135000`, so the in-place path is the real one. I also forced the mapped path once, to test it (see "What was tested").

## Never trust sizes (link to privilege escalation)

The numbers inside the archive (above all the **size**) were written by whoever made the file. If `ramfs` believed a size of 4 billion, a read would run far past the end of the module and copy whatever lies next to it in memory, possibly **kernel secrets**. The same family of bug (**trusting a length field that came from outside**) is behind a huge number of real exploits: a "small" file or network packet makes the kernel read or write memory it should not, and an attacker goes from low privilege to full control. That is the same theme as Milestone 6: the kernel is the guard, so it must **check everything that comes from below or from outside**.

So `ramfs.c` checks, for every header:

- the magic `ustar` and the header **checksum**;
- that the octal size field holds **only** octal digits (and is parsed in 64 bits, so it cannot wrap around to a small number);
- that the data (`offset + 512 + size`) **stays inside the module**; if not, parsing stops and the entry is not used;
- that the name is not empty, not too long, and has no `..` part.

The whole walk stops at the first all-zero block, as tar defines. Names are read with `strnlen`, which never runs past the field.

## Files added or changed

Added:

- `fs/vfs.c`, `include/vfs.h`: the VFS (open, read, close, stat, readdir, 16-slot fd table).
- `fs/ramfs.c`, `include/ramfs.h`: the tar parser and node table.
- `initrd/readme.txt`, `initrd/hello.txt`, `initrd/docs/about.txt`: the files on the RAM disk.

Changed:

- `Makefile`: builds `build/initrd.tar` (per build folder), copies it to `iso/boot/initrd.tar`, the ISO depends on it, `make clean` removes it, new sources added.
- `iso/boot/grub/grub.cfg`: `module /boot/initrd.tar`.
- `.gitignore`: `*.tar` and `iso/boot/initrd.tar`.
- `include/multiboot.h`: `MULTIBOOT_FLAG_MODS`, field comments, `struct multiboot_module`.
- `mm/pmm.c`, `include/pmm.h`: reserve the module frames; `pmm_frame_is_free` for the self-test.
- `mm/paging.c`, `include/paging.h`: `PAGING_IDENTITY_BYTES` now lives in the header so `kernel.c` can use it.
- `lib/string.c`, `include/string.h`: `strncmp`, `strncpy`, `strnlen`, `strchr`, `strrchr`.
- `kernel/kernel.c`: finds the module, mounts, lists, `cat`, self-tests, final fingerprint check. The Milestone 6 demo is unchanged.

## Real serial log (from `make log`)

```
Memory map from GRUB:
  base 0x0  length 0x9FC00  usable
  ...
Physical memory: 32425 frames free of 32639 (126 MiB free)
Module: initrd at physical 0x135000, 10240 bytes (3 frames reserved).
Module: its frames are kept out of the free pool (OK)
PMM test: got frames 0x134000 and 0x138000
...
initrd: inside the identity-mapped area, read in place.
VFS: RAM disk mounted at /. Fingerprint 0x4550F47C.

Files on the RAM disk:
  file  370 bytes  /readme.txt
  file  40 bytes  /hello.txt
  dir   /docs
  file  84 bytes  /docs/about.txt

--- /readme.txt ---
Hello! This file lives on the SinOS RAM disk.
...
If you can read this, the file system works. Welcome to Milestone 7!
--- end ---

VFS test: open nonexistent file gives -1 (OK)
VFS test: open the folder /docs for reading gives -1 (OK)
VFS test: NULL, empty and relative paths give -1 (OK)
VFS test: stat /docs is a folder, stat /hello.txt is a file (OK)
VFS test: read /hello.txt to the end, 40 bytes total (OK)
VFS test: read after the end gives 0 (OK)
VFS test: read on a closed fd gives -1 (OK)
VFS test: closing it again gives -1 (OK)
VFS test: /docs/about.txt opens and starts with "about.txt" (OK)
VFS test: read with a bad fd (99) gives -1 (OK)
...
All tasks finished. SinOS is still running.
Heap in use: 608 bytes. Free frames: 32409.
RAM disk check: fingerprint now 0x4550F47C, at boot 0x4550F47C (OK, unchanged)
```

**What it shows:**

- **The PMM handed out `0x134000`, the frame just BELOW the module** (`0x135000`) and never one inside it. Frames `0x135000 - 0x137FFF` are the module's 3 frames.
- **The listing is recursive**: `/docs` is listed as a directory and its file `/docs/about.txt` is found inside it.
- **The fingerprint at the end equals the one at boot.** In between, the tasks created stacks and the heap grew, and none of it touched the RAM disk.
- **Heap in use is 608 bytes**, up from 48 in Milestone 6. The difference is the ramfs node table (4 nodes of 140 bytes each, rounded up by the heap).
- The Milestone 6 lines (ring-3 `hello`, `cli` killed with exception 13, `poke` killed with exception 14, `trick` refused) are all still in the log. The user area moved from `0x106000` to `0x108000` only because the kernel grew.

### Older things still work

- Clean build, **0 warnings**.
- `make PANIC_TEST=1 log`, `make DIVZERO_TEST=1 log` and `make PAGEFAULT_TEST=1 log` still show their panic screens (the test panic, `CPU exception 0`, and the page fault at `0xDEAD0000`).

## What was tested, and what was NOT

Tested (really run):

- Everything in the log above.
- The reservation switched **off** on purpose (module frames got handed out: FAIL, mount failed, fingerprint CHANGED). Then switched back on.
- The "module above 16 MiB" path was **forced** once (by temporarily disabling the in-place branch): the module was mapped at virtual `0xC0000000` (virtual is not physical), and the listing, `cat` and the fingerprint were all correct. That temporary change is not in the code. It was **not** tested with a module that is really above 16 MiB, because GRUB placed ours low.

NOT tested:

- A **damaged or hostile archive**: a bad checksum, a lying size field, a header cut off at the end, a name with `..`. The code has checks for each, but I never fed it such an archive.
- A name that is too long, a prefix field, more than 128 entries, more than 16 open files.
- Tar entries of other kinds (symlinks, extended headers). They are skipped by the code, never run.
- A tar made by a different tool, or with `./` in front of names (`./readme.txt`). The code strips it, never run.

Limitations (on purpose for now):

- **Read-only.** Nothing can be created, written or deleted.
- **Not persistent.** It is RAM: a reboot loads the same archive again. (Check question 3.)
- A folder with **no header of its own** in the tar (a file `a/b.txt` but no entry `a/`) is not listed or stat-able as a folder, only its files exist.
- Only **one** mounted file system, at `/`. No `.` or `..` in paths, no current directory.
- The file system is **not locked**: it is only used before the tasks start. When tasks use it later (Milestone 8), it will need the same care as `kmalloc` (see the Milestone 5 limitation).
- Reading uses `memcpy` straight from the module. Callers must pass a valid kernel buffer. System calls will have to check user pointers (with `paging_user_ok`) before they pass them on.

## My own words (check-question answers)

Not answered yet. These are the three check questions for Milestone 7. Read the note first, then answer in your own words.

1. **What does a directory actually contain?**
   _(Sin to answer)_
2. **Why bother with a VFS layer instead of reading the RAM disk directly?**
   _(Sin to answer)_
3. **What would we need to add to save files that survive a reboot?**
   _(Sin to answer)_
