# Whole-project review and small fixes (Nov 16, 2026)

## What we did

Sin asked for a look over everything, to find and fix bugs. The review read the system call door, the program loader, tasks and scheduler, paging, the heap, the VFS, the shell, the interrupt code, the keyboard driver and kprintf. `fs/fat16.c` was only skimmed (its function list and checks), not read line by line. The boot code, the ATA driver, the PMM, the RAM disk and the timer were **not** re-read this time.

Nothing serious was found. Four small things were fixed.

## The four fixes

1. **The shell lost count after 8 words** (`kernel/shell.c`). The line was cut into at most 8 words, and whatever came after was glued onto the 8th word with its spaces. So `write` and `append` saved extra spaces from there on, and the notes said "at most 6 words of text". Now the limit is 64 words, which is more than a 127-character line can ever hold. The 6-word limit is gone.

2. **`cat` stopped at the first 0 byte** (`kernel/shell.c`). It printed each chunk as a C string, and a C string ends at a 0 byte. Picture reading a book aloud and stopping at the first blank page, even though the book goes on. A text file has no 0 bytes, so nobody noticed, but `cat /bin/hello` showed only scraps. Now `cat` prints byte by byte and shows a `.` for anything that is not a normal character. It also prints the reason if the disk reports an error in the middle of a read (before, it just stopped silently).

3. **`kmalloc` with a gigantic size** (`mm/heap.c`). The size is rounded up to a multiple of 8. For a size just under 4 GiB, the rounding wraps round past zero (like a car's mileage counter rolling from 999999 to 000000), and the caller would get a tiny 8-byte block while believing it was huge. Nobody asks for that much today, but it is the classic start of a memory-corruption bug, so such a request is now refused.

4. **Very long sleeps woke too early** (`proc/task.c`). `task_sleep` worked out `ms * hz`, and that overflows for sleeps of about 12 hours or more. Same mileage-counter problem. A user program can ask for any number through the sleep system call. The sum is now done in two parts so it cannot overflow.

## Tested

`make shelltest` (GRUB path, QEMU without a window), now 46 commands. The 40 old ones gave the same results as before. New: an 11-word `echo`, `cat /bin/hello` (prints the whole file with dots), a 10-word `write` with a double space (saved as `a b c d e f g h i j`, 20 bytes), `cat` and `rm` of it. `make data-fsck` was clean afterwards.

NOT tested: the own-bootloader path with these changes, the QEMU window, the giant `kmalloc` and the 12-hour sleep (both are fixes by reading the code; nothing in SinOS triggers them).

## Things noticed and left alone

- **Out of memory while starting a task panics the whole kernel** (`task_new` in `proc/task.c`) instead of just failing `run`. With 128 MiB and tiny programs it cannot happen today.
- **The heap and the VFS's open-file table have no lock of their own.** It is safe today because every user of them either switches interrupts off or is the only task that uses them (the shell). A second task that opens files would need a lock there.
- **`mutex_unlock` does not check who holds the key.** Any task could hang up a key it never took.
- The stale line "at most 6 words" in `stretch-disk-and-fat.md` is replaced by this note.

## Next stretch idea

Pixel graphics and a tiny game (not started).
