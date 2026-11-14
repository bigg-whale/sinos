# Milestone 8: Shell and program loader (Nov 14, 2026)

## What we did

SinOS now has a **shell**: a prompt (`sinos> `) where you type commands. One of the commands is `run`. `run hello` finds the file `/bin/hello` on the RAM disk, builds a brand new **process** for it, runs it in ring 3, waits until it ends, and gives you the prompt back. The program `hello` is **not part of the kernel**. It is compiled on its own, packed into the RAM disk, and loaded by a new piece of kernel code, the **ELF loader** (`proc/elf.c`).

To make this safe, every process now gets its **own address space** (its own page directory). A program that crashes is killed alone, its memory is given back, and the shell carries on.

Like Milestones 6 and 7, this note is long on purpose: read it one section at a time.

## The big idea: program versus process

A **program** is a file: bytes sitting on a disk. A **process** is a program that is **running**: it has its own memory, its own place in the scheduler, and a start and an end. That is the answer to check question 3.

Real-world picture: **a recipe and a cook in a kitchen**.

| Kitchen | SinOS |
| --- | --- |
| the recipe card | the program: the file `/bin/hello` |
| the card sits in a drawer, doing nothing | the file sits in the RAM disk, doing nothing |
| a cook who reads the card and makes the dish | a process (task) made from the file |
| the cook's own counter, bowls and ingredients | the process's own address space |
| two cooks using the same card at the same time | two `run hello` at once: two processes, one file |
| a cook who burns the dish | a process that crashes |
| the kitchen manager who sends that cook home and cleans the counter | the kernel killing the process and freeing its memory |
| the manager at the pass checking every order | the shell |

You can use one recipe a hundred times. Each cook starts with a clean counter. The recipe card is never changed.

`programs/hello.c` proves this. It has two counters:

```c
static unsigned runs = 100;   /* .data: its start value is stored in the file */
static unsigned zeroed;       /* .bss: not stored in the file, starts as 0 */
```

`main` adds 1 to both and prints them. Every run prints `runs=101 zeroed=1`, never 102 or 2. The first run changed the numbers, but in **its own** memory, and that memory was thrown away when it ended. The next run is a new process made from the same file, so it starts again from 100 and 0.

## The shell (`kernel/shell.c`)

The shell is an ordinary **ring 0 kernel task**. It is not a user program (yet). Task 0 starts it with `task_create("shell", shell_main)` once the boot demos are finished. Task 0 stays the idle task.

What it does, forever:

```
   print "sinos> "
        |
        v
   read one line  <--- keyboard (ring buffer)  AND  serial port
        |
        v
   cut the line into words   "echo hi  you"  ->  "echo" "hi" "you"
        |
        v
   compare the first word with the command names, run that command
        |
        +----------> back to the top
```

### Reading a line

Before this milestone the keyboard interrupt printed each key at once (an echo). Now it only drops the character into a **ring buffer** of 128 slots (`drivers/keyboard.c`). The shell picks characters out with `keyboard_getchar()`.

Real-world picture: **a mailbox**. The postman (the interrupt) drops letters in whenever he comes. You (the shell) empty the box when you have time.

```
   128 slots drawn as a clock face:

        slot 0  1  2  3  4  5  ...  127
         [ ][ ][a][b][c][ ][ ] ...  [ ]
                 ^        ^
                tail     head
         (reader takes   (interrupt puts
          from here)      the next one here)

   head == tail            means EMPTY
   head one step behind    means FULL (one slot stays unused);
   tail                    a new key is dropped
   when a hand reaches slot 127, it jumps back to slot 0
```

Each hand has **one owner**: only the interrupt moves `head`, only the reader moves `tail`. The reader also switches interrupts off for a moment while it looks, so the interrupt can never strike half way through a read.

The shell also reads the **serial port** (`serial_getchar()` in `drivers/serial.c`, new). It checks bit 0 of the serial line status ("a byte has arrived"). If nothing came, it returns -1 without waiting. This is how the automatic test **types into the shell**: it pipes text into QEMU's serial port.

When neither has a character, the shell calls `task_sleep(10)` (nap for 10 ms) and tries again. It does not burn the CPU in a tight loop. Picture a waiter who looks at your table every few seconds instead of standing next to it and staring.

Because the keyboard driver no longer echoes, the **shell echoes** each character itself. Backspace prints `\b \b` (step back, blank, step back). Enter ends the line. Lines are at most 127 characters; extra characters are ignored.

### Cutting the line into words

`split_words` walks the line, turns every run of spaces into 0 bytes, and remembers where each word starts. At most 8 words are used. `echo bye   from   the shell` becomes `bye from the shell` because the extra spaces vanish.

### The commands

| Command | What it does |
| --- | --- |
| `help` | lists the commands |
| `clear` | clears the screen |
| `echo <text>` | prints the words |
| `ls [path]` | lists a folder (default `/`), using the Milestone 7 VFS |
| `cat <path>` | shows a file, 64 bytes at a time |
| `ps` | lists the tasks (`task_list`) |
| `mem` | free frames and heap use |
| `uptime` | seconds and ticks since boot |
| `run <name>` | start `/bin/<name>` and wait for it |

`run` refuses a name that contains `/` (so `run ../bin/hello` is refused: you cannot escape from `/bin`) and a name longer than 32 characters. Then it builds the path `/bin/<name>`, calls `elf_spawn`, and naps (`task_sleep(20)`) while `task_alive(id)` says the process still lives. So the shell **waits** for each program.

## Separate user programs (`programs/`)

Until now, the ring 3 test programs were **inside the kernel**, in `user/programs.c`. Now real programs are separate files:

- `programs/hello.c`, `programs/crash.c`: the programs.
- `programs/start.c`: the first code every program runs. The loader says "start at `_start`". `_start` calls `main()`, and when `main` returns it calls `sys_exit(code)`. On Linux this job is done by a file called **crt0** ("C runtime zero"). Without it, a program that returned from `main` would run off into garbage.
- `programs/program.ld`: the **linker script**. It says where the pieces go.

The linker script puts the program at **`0x40000000` (1 GiB)** and starts each kind of section on a new 4 KiB page (`.text`, `.rodata`, `.data`, `.bss`), so that code can later be mapped read-only and data writable. Two programs can use the same addresses because each lives in its own address space.

The programs include only `user/user.h` (the system call wrappers). They never see the kernel's functions. The Makefile builds each one with `-fno-pic` (plain fixed addresses) into `build/programs/NAME.elf`, copies them into a staging folder `build/initrd-root/bin/`, and then packs the staging folder (`initrd/` content plus `/bin`) into the tar archive, exactly as in Milestone 7. `initrd/bin/notes.txt` is a plain text file that is **not** a program, put there on purpose to see the loader refuse it.

## ELF: the instruction sheet

A program file is not just code. It has a **header** that says which part goes where in memory and where to start. The format Linux uses is **ELF** (Windows `.exe` uses a similar one called PE). That is the answer to check question 1: when you double-click an `.exe`, Windows reads the header, creates a new process with a fresh address space, copies each part of the file to the address the header names, creates a thread that starts at the entry address, and lets it run. SinOS does the same six steps below.

Real-world picture: **flat-pack furniture**. The instruction sheet (the header) says "board A goes at the bottom, board B on the left, start with step 1". The loader is the person who assembles it, and it does not trust the sheet blindly.

```
 +--------------------+  byte 0
 | ELF header (52 B)  |  "\x7F" "ELF", 32-bit?, x86?, entry address,
 |                    |  where the program headers are, how many
 +--------------------+
 | program headers    |  one 32-byte line per piece ("segment")
 | (32 B each)        |
 +--------------------+
 | code bytes         |  the pieces themselves
 | data bytes         |
 +--------------------+
```

### The ELF header fields we use

| Field | Meaning | What we require |
| --- | --- | --- |
| `ident[0..3]` | magic: `7F 'E' 'L' 'F'` | exactly that |
| `ident[4]` | class | 1 = 32-bit |
| `ident[5]` | byte order | 1 = little-endian (x86) |
| `ident[6]` | ELF version | 1 |
| `type` | kind of file | 2 = executable |
| `machine` | which CPU | 3 = Intel x86 |
| `entry` | address of the first instruction | must lie inside a loaded segment |
| `phoff` | where the program headers start in the file | table must fit in the file |
| `phentsize` | size of one program header | must be 32 |
| `phnum` | how many program headers | 1 to 16 |

### The program header fields we use

| Field | Meaning |
| --- | --- |
| `type` | 1 = **LOAD**: "put this piece in memory". Other types are skipped. |
| `offset` | where the piece's bytes start in the file |
| `vaddr` | where the piece goes in memory |
| `filesz` | how many bytes come from the file |
| `memsz` | how big the piece is in memory (at least `filesz`) |
| `flags` | `R` read, `W` write, `X` run. We only look at `W`. |

### The real `readelf -l` result for `hello`

```
entry point 0x40000000

LOAD  offset 0x1000  vaddr 0x40000000  filesz 0x10c5  memsz 0x10c5  flags R E
LOAD  offset 0x3000  vaddr 0x40002000  filesz 0x0004  memsz 0x1004  flags RW
```

Read it like this:

- **Segment 1** (code and read-only data, `R E` = readable and runnable, not writable). The bytes at file offset `0x1000` go to `0x40000000`. `filesz == memsz`, so every byte comes from the file.
- **Segment 2** (data, `RW` = readable and writable). Only **4 bytes** come from the file: that is `runs = 100`. But the piece is `0x1004` bytes long in memory. The extra `0x1000` bytes are the **`.bss`** (here just `zeroed`, but the linker script gives `.bss` its own page). `.bss` is "memory that starts as zeros". It is not stored in the file, because storing thousands of zero bytes would waste space. The loader makes them by wiping memory.
- The entry point is the very start of segment 1: `_start` from `start.c`.

## The loader (`proc/elf.c`), step by step

`elf_spawn(path)` does these steps:

1. **Read the whole file** from the VFS into a heap buffer (refuse a folder, a missing file, a file smaller than a header or bigger than 256 KiB).
2. **Check the ELF header** (see the table above).
3. **Make a new address space**: `paging_new_dir()`.
4. **For every LOAD segment**: check it, take fresh frames, map them at `vaddr` **in the new address space**, copy the `filesz` file bytes in, leave the rest as zeros (this is the `.bss`). Pages of a segment **without** the `W` flag are mapped **read-only**: code cannot be overwritten by the program itself. Pages with `W` are mapped writable. All pages get `PAGE_USER` so ring 3 may use them.
5. **Check the entry point** is inside one of the loaded segments, and build the **stack**: 4 pages (16 KiB) just below 3 GiB (`0xBFFFC000 .. 0xC0000000`). The page below them is left **unmapped** as a **guard page**, like the empty parking space in Milestone 6.
6. **Create the task** with `task_create_process(name, entry, stack_top, dir)`. It starts in ring 3 at `entry`, with `esp` at the top of the stack, using the same `iret` trick as in Milestone 6 (`enter_user_mode`).

If anything fails in the middle, `paging_free_dir` gives back the half-built address space and the file buffer is freed. Nothing leaks.

### Every fresh frame is wiped

Each new frame is filled with zeros (`memset(frame, 0, 4096)`) before the program sees it. Otherwise a program could read whatever the **previous owner** of that frame left there: maybe another program's data, maybe the kernel's. Same idea as the wiped user stack in Milestone 6.

### The kernel keeps interrupts off while loading

`elf_spawn` calls `irq_save()` at the start and `irq_restore()` at the end. The frame allocator (PMM), the heap and the VFS open-file table are shared by every task and **do not lock themselves**. If the timer switched to another task in the middle, two tasks could change the same table at once and corrupt it. Loading a small program takes much less than one 10 ms tick, so the simple fix is: do not let the timer interrupt us. (This was the "not locked" limitation noted in Milestone 7.)

## Never trust the file (link to privilege escalation)

Same theme as the system call pointers in Milestone 6 and the tar sizes in Milestone 7. **Every number in the ELF file is untrusted input**. Whoever made the file chose them. If the loader believed a segment that said "put me at the kernel's address" or "copy 4 billion bytes", a "program" could overwrite the kernel or read memory it should not see. That is how a low-privilege file becomes full control.

What the loader checks, and why:

| Check | Why |
| --- | --- |
| magic is `7F 'E' 'L' 'F'` | not an ELF file at all (like `notes.txt`) |
| 32-bit, little-endian, version 1 | a different layout would make every field mean something else |
| type = executable, machine = x86 | a library or an ARM file cannot run here |
| `phentsize` is exactly 32 | otherwise our struct would read the wrong bytes |
| `phnum` is 1 to 16 | no empty file, and a tiny upper limit for the table size |
| program header table inside the file | no reading past the end of the buffer. Written as `table_bytes > size - phoff` so it **cannot overflow** |
| file size at least the header, at most 256 KiB | no 4 GiB "file" eating all the memory |
| `filesz <= memsz` | a piece cannot claim more file bytes than memory |
| file bytes inside the file: `offset <= size - filesz` | no copying from beyond the buffer (again overflow-safe) |
| `vaddr >= 1 GiB` and `vaddr + memsz` below the stack guard | the segment must stay inside the program's own area, never the kernel's. Written as `memsz <= LOAD_HIGH - vaddr` so it cannot wrap round |
| entry point inside a loaded segment | otherwise the program would start in empty space |
| `paging_map_in` also refuses any address outside 1 GiB to 3 GiB | a second lock on the same door |

**Why the "cannot overflow" wording matters:** with 32-bit numbers, `offset + filesz` can wrap around to a small value and sneak past a check like `offset + filesz <= size`. So every check is written as a **subtraction on the safe side**, as in Milestone 7.

## One address space per process (check question 2)

**Why does each program get its own address space?** So one program cannot read, change or break another program or the kernel. Without it, one bad program could overwrite its neighbour's data, and every program would need a different address in memory. With it, every program can use the **same** addresses (`0x40000000` for all) and never meet.

Real-world picture: **a hotel**. Every guest gets their **own ledger page** for the guest floors. "Room 5" in guest A's ledger and "room 5" in guest B's ledger are different real rooms, and neither can even name the other's. The **staff floors** (the kernel) are printed the same in every ledger, because a guest's request has to reach the staff.

In SinOS terms (`mm/paging.c`, `include/paging.h`):

- The **kernel directory** is the one from Milestone 4. Kernel tasks and the Milestone 6 test programs use it.
- Every program from a file gets **its own page directory** (one frame).
- The directory has 1024 entries. Each entry covers 4 MiB. Entries **256 to 767** (addresses `0x40000000` to `0xBFFFFFFF`, that is `PROCESS_USER_START` to `PROCESS_USER_END`) are **private**: they start empty and belong to this process only.
- All the **other** entries are **copies of the kernel directory's entries**. They point at the very same page tables, so the kernel (code, heap, stacks, the screen) looks the same from every process.

```
   kernel directory          process A's directory      process B's directory
   +------------------+      +------------------+      +------------------+
   | 0..255   kernel  |----->| 0..255   copy    |      | 0..255   copy    |
   |                  |      |   (same tables)  |      |   (same tables)  |
   +------------------+      +------------------+      +------------------+
   | 256..767 (unused |      | 256..767 PRIVATE |      | 256..767 PRIVATE |
   |   by the kernel) |      |  A's own frames  |      |  B's own frames  |
   +------------------+      +------------------+      +------------------+
   | 768..1023 kernel |----->| 768..1023 copy   |      | 768..1023 copy   |
   +------------------+      +------------------+      +------------------+
```

### Switching

The scheduler (`schedule()` in `proc/task.c`) now ends every switch with `paging_switch_dir(next->page_dir ? next->page_dir : paging_kernel_dir())`. It loads the next task's directory into the **CR3** register, the register that tells the CPU which directory to use. This is safe in the middle of kernel code, because the kernel part is the same in every directory. Writing CR3 also empties the TLB (the CPU's notebook of recent address answers), so we skip the write when nothing changes.

### Keeping the kernel part in sync

If the kernel later needs a **new** page table for a kernel address (say the heap grows past a 4 MiB border), the entry is added to the kernel directory. Every process directory would not see it, and the kernel would vanish from view while that process runs. So `kernel_pde_changed` copies such a change into **every** process directory. For this, `paging.c` keeps a registry of up to **32** process directories.

### Other changes in `paging.c`

- `paging_user_ok` (the system call pointer check) now checks the directory **in CR3**, so it asks "is this pointer valid in the calling program's own address space?", not in the kernel's.
- `paging_free_dir` frees everything a process owned: each private frame, each private page table, and the directory itself. It never touches the shared kernel tables. It panics if the directory is still in CR3.
- `task_reap` (in `proc/task.c`) calls `paging_free_dir` when a dead process is cleaned up. It runs as task 0, on the kernel directory, so the dead directory is not in CR3.
- `task_alive(id)` tells the shell whether a process is still around.
- `ps` now shows `ring 3, own memory` for these processes.

## Files added or changed

Added:

- `kernel/shell.c`, `include/shell.h`: the shell.
- `proc/elf.c`, `include/elf.h`: the ELF loader (`elf_spawn`).
- `programs/start.c`, `programs/hello.c`, `programs/crash.c`, `programs/program.ld`: the separate user programs.
- `initrd/bin/notes.txt`: a text file in `/bin` that the loader must refuse.
- `scripts/shell-test.sh`: the automatic shell test (types commands over the serial port).

Changed:

- `Makefile`: builds each program in `programs/` into its own ELF, packs them into `/bin` through the staging folder `build/initrd-root`, new `make shelltest`, new sources added.
- `mm/paging.c`, `include/paging.h`: one page directory per process (new, switch, map in, free), registry of 32, `paging_user_ok` uses CR3.
- `proc/task.c`, `include/task.h`: `page_dir`, `user_esp`, `name_buf` in the task; `task_create_process`, `task_alive`; directory switch in `schedule()`; `task_reap` frees the address space.
- `drivers/keyboard.c`, `include/keyboard.h`: 128-byte ring buffer and `keyboard_getchar()`; no more echo.
- `drivers/serial.c`, `include/serial.h`: `serial_getchar()`.
- `kernel/kernel.c`: starts the shell after the boot demos.

## Real serial log (from `make shelltest`)

```
SinOS shell. Type 'help' for commands.
sinos> Timer: 2 seconds of uptime (200 ticks)
Timer: 3 seconds of uptime (300 ticks)
help
Commands:
  help         show this list
  clear        clear the screen
  echo <text>  print the text
  ls [path]    list a folder (default /)
  cat <path>   show the contents of a file
  ps           list the tasks
  mem          show memory use
  uptime       show how long SinOS has been running
  run <name>   start the program /bin/<name> and wait for it
sinos> ls /
dir  0 bin
dir  0 docs
file 40 hello.txt
file 370 readme.txt
sinos> ls /bin
file 8692 crash
file 12848 hello
file 85 notes.txt
sinos> mem
frames: 32402 free of 32639 (129608 KiB free of 130556 KiB)
heap:   9472 bytes used, 43680 bytes free
sinos> run hello
Hello from userland! I am process 8, loaded from /bin/hello.
  my counters: runs=101 zeroed=1 (always 101 and 1: fresh memory every run)
  where my code lives: 1024 MiB into my own address space
[Task 8 'hello' exited with code 0]
sinos> run hello
Hello from userland! I am process 9, loaded from /bin/hello.
  my counters: runs=101 zeroed=1 (always 101 and 1: fresh memory every run)
  where my code lives: 1024 MiB into my own address space
[Task 9 'hello' exited with code 0]
sinos> ps
Tasks:
  id 7  ring 0  running  turns=705  shell
  id 0  ring 0  ready  turns=731  kernel (idle)
sinos> run crash
crash: I will now write to kernel memory at 0x100000...

[Task 10 'crash' killed: CPU exception 14: Page fault, at address 0x40000046, it tried to write to address 0x100000]
sinos> run notes.txt
run: /bin/notes.txt: not a SinOS program (bad ELF header)
run: could not start notes.txt
sinos> run nope
run: /bin/nope: no such file
run: could not start nope
sinos> run ../bin/hello
run: name must not contain '/'
sinos> echo bye   from   the shell
bye from the shell
sinos> uptime
up 14 seconds (1495 ticks)
sinos> mem
frames: 32402 free of 32639 (129608 KiB free of 130556 KiB)
heap:   9472 bytes used, 43680 bytes free
sinos> frobnicate
frobnicate: unknown command. Type 'help'.
```

(The `Timer:` lines appear in the middle of the first prompt because the boot demo's timer task was still printing while the shell started. The commands were typed through the serial port by `scripts/shell-test.sh`.)

**What it shows:**

- **`run crash` is killed, the shell survives.** The program tried to write to `0x100000` (kernel memory). The CPU raised a page fault (exception 14) at the instruction at `0x40000046`, inside the program's own code. The kernel killed only that process. The next prompt appears and the next commands work.
- **`run notes.txt` is refused** with "bad ELF header": the file is plain text, so the magic bytes are wrong.
- **`run nope`**: no such file. **`run ../bin/hello`**: refused because the name contains `/`.
- **No memory leaked.** `mem` says `32402` free frames **before** running anything, and `32402` again **after** two `hello` runs and one `crash`. Every frame, page table and directory was given back (`paging_free_dir`).
- **`ps` shows only the shell and the idle task** after the programs ended. The finished processes are gone.
- **Process ids go up: 8, 9, 10.** Every run is a new process with a new id. Each `hello` printed its own id.
- **`runs=101 zeroed=1` both times.** That is "fresh memory every run" (see the first section).

### Older things still work

- Clean build, **0 warnings**.
- `make log` still shows the Milestone 6 results (`cli` killed with exception 13, `poke` killed with exception 14, `trick` refused, `spin` and `hello` exit with code 0) and the Milestone 7 RAM disk fingerprint check says OK.
- `make PANIC_TEST=1 log`, `make DIVZERO_TEST=1 log` and `make PAGEFAULT_TEST=1 log` still show their panic screens.

## Known limitations and what was NOT tested

Tested (really run):

- `make`: clean build, 0 warnings.
- `make shelltest` (new): boots without a window, pipes commands into the serial port, and the log above came out.
- Typing `run hello` on the **emulated keyboard** worked, using the QEMU monitor command `sendkey`.
- `make log` and the three panic test builds (see "Older things still work").

NOT tested:

- The `cat` and `clear` commands **in the automatic test** (the code is written, but the test never typed them).
- Typing on a **real physical keyboard**. Only QEMU's emulated one was used.
- Programs **bigger than a few KB** (the biggest is 12848 bytes). The 256 KiB limit and multi-page copying across many pages never ran with a big file.
- A **hand-crafted malicious ELF**: wrong sizes, a segment at a kernel address, an entry point outside the segments. The code has a check for each, but the only bad file I tried was a text file.
- Running **more than one program at the same time**. The shell waits for each program, so there was never more than one.

Limitations (on purpose for now):

- Page tables and loaded program frames must be **below 16 MiB**, because they are written through their physical address (the identity-mapped area from Milestone 4). A frame above 16 MiB is refused and the loader reports "out of memory". The PMM hands out the lowest frames first, so this is fine for now.
- The Milestone 6 test programs still run in the kernel's directory. The area that holds them (`user/programs.c`, around `0x108000`) is still **open to ring 3 in every address space**, because that part of the kernel directory is copied into every process. A real OS would not allow that.
- Programs cannot read keyboard input or files yet. There is no `read` or `open` system call.
- No **arguments** are passed to programs (`run hello foo` ignores `foo`).
- The shell **waits** for each program. There are no background jobs.
- At most **32 processes** at once (the directory registry).
- The shell is a ring 0 kernel task, not a user program.

## How to try it yourself

Run `make run` in WSL (the Makefile builds everything). After the boot demos finish, a prompt appears. Try:

```
help
ls /bin
run hello
run hello
run crash
mem
```

Run `run hello` twice and look at the counters. Run `mem` before and after and compare the free frames. Try `run notes.txt` and `run nope` to see the refusals.

## My own words (check-question answers)

Not answered yet. These are the three check questions for Milestone 8. Read the note first, then answer in your own words.

1. **What happens, step by step, when you double-click an `.exe` on Windows?**
   _(Sin to answer)_
2. **Why does each program get its own address space?**
   _(Sin to answer)_
3. **What's the difference between a program and a process?**
   _(Sin to answer)_
