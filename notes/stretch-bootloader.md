# Stretch goal: our own bootloader (Nov 16, 2026)

## What we did

Until now SinOS was started by **GRUB**, a ready-made bootloader. Now SinOS can also start itself with **a bootloader we wrote**: two small assembly programs, `boot/stage1.asm` and `boot/stage2.asm`.

- `make run` still boots through GRUB. It works exactly as before.
- `make run-own` is the new path. It builds a raw **disk image** (`build/sinos-disk.img`) and boots it with our own two stages. No GRUB is involved.
- **The kernel was not changed at all.** Not one line of C or of `boot/boot.asm`.
- The last GRUB-only version of the project is saved as the git tag `milestone-8-grub`, so you can always go back to it.

Why do this? Because "the bootloader" is the one part of an OS that most people never see. Writing it shows what GRUB did for us all along: switch the CPU into 32-bit mode, load the kernel, and leave a report about the memory.

This note is long on purpose. Read it one section at a time.

## The big idea: booting is a relay race

When you press the power button, the CPU starts in its oldest, simplest state: **real mode** (16-bit, the way the 1981 PC worked). The **BIOS** (the small program built into the motherboard) wakes up, finds a disk, and does exactly one thing for us:

> It copies the **first 512 bytes** of the disk (called **sector 0**) to memory address `0x7C00`, and jumps there.

Only 512 bytes. That is smaller than this paragraph. A real loader needs far more room: it must switch on memory, read a memory map, find the kernel, unpack an ELF file and switch CPU modes. It will not fit.

So we use **two stages**, like a relay race:

```
   BIOS ---> STAGE 1 ---> STAGE 2 ---> KERNEL
   (built    512 bytes    8 KiB        the real
    into     one job:     the big      SinOS
    the PC)  "load       loader
             stage 2"
```

Real-world pictures (the same ones as in the asm comments):

- **Stage 1 is the key under the doormat.** It is tiny and cannot do much. But it opens the door for the person who can.
- **Stage 2 is the moving crew.** They unlock the big gate (A20), draw a floor plan of the building (memory map), carry the furniture in from the truck (disk to memory), put each piece in its right room (unpack the ELF), leave a handover sheet on the table (the Multiboot info), and leave.
- **The kernel is the new owner** who moves in. It does not care who the movers were, as long as the handover sheet looks the same.

Two **new words**:

- **Sector**: the smallest piece a disk reads at once. 512 bytes. The disk is a long row of numbered sectors: 0, 1, 2, ...
- **LBA** (Logical Block Address): "give me sector number N". Just the sector's number.

## The disk image layout

There is **no file system** on this disk. No folders, no file names. The disk is only a row of numbered sectors, and each piece sits at a fixed place:

```
 sector:  0        1 ........ 16   17 ................ 119   120 ........ 179   180 ... end
         +--------+--------------+------------------------+-------------------+----------+
         | STAGE 1|   STAGE 2    |   KERNEL (sinos.bin)   |  INITRD (tar)     |  padding |
         | 512 B  | 16 sectors   | ELF file, 52228 bytes  |  30720 bytes      |  zeros   |
         |        | = 8 KiB      | = 103 sectors          |  = 60 sectors     |  up to   |
         |        | (padded)     |                        |                   |  1 MiB   |
         +--------+--------------+------------------------+-------------------+----------+
```

| Part | First sector | Sectors | Size |
| --- | --- | --- | --- |
| stage 1 | 0 | 1 | 512 bytes |
| stage 2 | 1 | 16 | 8 KiB (padded with zeros) |
| kernel ELF | 17 | 103 | 52228 bytes (rounded up to 103 whole sectors) |
| initrd (RAM disk) | 120 | 60 | 30720 bytes |
| padding | 180 | rest | zeros, so the image is a whole 1 MiB |

(103 sectors is 52736 bytes. The file is 52228 bytes, so the last sector is partly empty. 17 + 103 = 120.)

**How does stage 2 know where the kernel is, with no file system?** It does not look. **The Makefile tells it, at build time.** When `make` builds stage 2 it measures the real sizes of `sinos.bin` and `initrd.tar`, works out the sector numbers, and passes them to the assembler as `-D` defines:

```
nasm -f bin -DSTAGE2_SECTORS=16 \
     -DKERNEL_LBA=17 -DKERNEL_SECTORS=103 \
     -DINITRD_LBA=120 -DINITRD_SECTORS=60 -DINITRD_BYTES=30720  boot/stage2.asm
```

A `-D` define is a number given to the assembler from outside, like writing a number on a sticky note and pasting it into the code before it is assembled. So the sector numbers are **baked into stage 2**. If the kernel gets bigger, `make` rebuilds stage 2 with new numbers. This is done by the `DISK_LAYOUT` snippet in the Makefile. The target `STAGE2_SECTORS := 16` is also given to stage 1, so stage 1 knows how many sectors to read.

Real-world picture: **a warehouse with no catalogue**. The delivery note (the Makefile) says "kernel is on shelf 17, 103 boxes; RAM disk is on shelf 120, 60 boxes". The worker (stage 2) just walks to those shelves.

## Stage 1 step by step (`boot/stage1.asm`)

1. **The BIOS puts us at `0x7C00`** and jumps there. The file starts with `org 0x7C00`, which tells the assembler "all addresses in this file are counted from `0x7C00`".
2. **Set up the segments and the stack.** In real mode, memory addresses are made from a *segment* number and an *offset*. The BIOS promises nothing about them, so we set `ds`, `es` and `ss` to 0, which means "addresses mean what they say". The **stack** (the scratch pile that `call` and `push` use) is put at `0x7C00` and **grows downward**, away from our code. A jump `jmp 0x0000:.fix_cs` also makes the code segment `cs` equal to 0, because some BIOSes start us as `07C0:0000`, which is the same place under a different name.
3. **Save `dl`.** The BIOS leaves the number of the disk it booted from in the register `dl` (0x80 means the first hard disk). We store it in memory (`boot_drive`), because every disk read needs it.
4. **Print "SinOS boot: stage 1"** on the screen, with BIOS call `int 0x10, ah = 0x0E` (one character at a time). Note: it goes to the **screen only**, not the serial port.
5. **Read stage 2 with `int 0x13, ah = 0x42`.** This BIOS call is named "extended read": it reads sectors **by number (LBA)**. We describe the job on a small form called the **Disk Address Packet** (DAP), 16 bytes:

   | Field | Value | Meaning |
   | --- | --- | --- |
   | size | `0x10` | the form is 16 bytes long |
   | (reserved) | 0 | always 0 |
   | count | `STAGE2_SECTORS` = 16 | how many sectors |
   | offset, segment | `0x7E00`, `0x0000` | where to put them |
   | start | 1 | first sector (we are sector 0, so stage 2 starts at 1) |

   `si` points at the form, `dl` has the disk number. If the BIOS fails, it sets the **carry flag** (a one-bit "something went wrong" signal in the CPU), and we jump to `disk_error`, which prints a message and stops.
6. **Jump to `0x7E00`.** That is `0x7C00 + 0x200` (512 bytes), the first byte after stage 1. So stage 2 sits right behind stage 1 in memory. We pass `dl` along first, so stage 2 knows the boot disk too.
7. **The signature.** The BIOS only boots a sector whose **last two bytes** are `0x55` then `0xAA`. The file is padded with zeros up to byte 510 (`times 510 - ($ - $$) db 0`), then `dw 0xAA55` (stored low byte first). The `times` line also makes the **build fail** if stage 1 ever grows beyond 510 bytes.

## Stage 2 step by step (`boot/stage2.asm`)

Stage 2 has two halves. **Part 1 runs in real mode** (16-bit, the BIOS works). **Part 2 runs in protected mode** (32-bit, no BIOS). See the table further down.

On entry it sets up segments and a stack at `0x7C00` again (the stack grows down below stage 1), saves `dl`, and prints `SinOS boot: stage 2`. The `print` routine writes every character to **both the screen and the serial port** (COM1, port `0x3F8`). That is why the messages of stage 2 show up in the terminal log.

### 1. A20: the gate to memory above 1 MiB

**Story.** The first PC (1981) had 20 address wires, named A0 to A19. With 20 wires the highest address is 1 MiB minus one. If a program asked for address "1 MiB + 5", the wires could not show the extra bit, so the address **wrapped around** to address 5. Some old programs depended on that wrap. When newer PCs got more wires, wire number 20 (**A20**) was given an **on/off switch**, **off at power-on**, to keep those old programs working. While A20 is off, bit 20 of every address is forced to 0, so every odd megabyte (1 MiB to 2 MiB, 3 MiB to 4 MiB, ...) cannot be reached. Our kernel lives at 1 MiB, so **the switch must be on**.

Real-world picture: **a lift that skips every second floor** until someone turns a key.

**The test (`check_a20`).** With A20 off, address `FFFF:0510` (which is `0x100500`) wraps to `0x000500`. So:

1. Remember the bytes at `0x000500` and `0x100500`.
2. Write `0x00` to `0x000500` and `0xFF` to `0x100500`.
3. Read `0x000500`. If it now says `0xFF`, the second write landed on the first place, so it **wrapped**: A20 is **off**. If it still says `0x00`, they are different places: A20 is **on**.
4. Put both bytes back.

**Two ways to switch it on** (tried one after the other, testing after each):

1. **Ask the BIOS:** `int 0x15` with `ax = 0x2401`.
2. **"Fast A20":** set bit 1 of I/O port `0x92`. Bit 0 of the same port would **reset the PC**, so the code forces it to 0.

If both fail, stage 2 prints "cannot switch on the A20 line" and stops. On success it prints `  A20 line is on`.

### 2. The memory map (E820) and the handover sheet (`build_info`)

The kernel needs to know **which parts of memory are real RAM** and which belong to the hardware. GRUB used to hand over this list. Now we get it from the BIOS ourselves, with `int 0x15, eax = 0xE820`.

- Each call returns **one region**: "from this address, this many bytes, of this type" (type 1 = free RAM). A region is **20 bytes**.
- `ebx` is the BIOS's **bookmark**. Start with `ebx = 0`. The BIOS updates it, and when it is back to 0 after a call, that was the last region.
- `edx` must hold the letters `SMAP` (`0x534D4150`), a password for this call. The BIOS must answer `SMAP` too, or we stop.

**The trick.** The kernel expects the **Multiboot** format. A Multiboot map entry is the same 20 bytes **with a 4-byte `size` field in front** (24 bytes in all). So stage 2 writes `size = 20` first, then asks the BIOS to write its 20 bytes **4 bytes further in** (`add di, 4`). The result is already a finished Multiboot entry. No converting is needed.

Real-world picture: **a form with a pre-printed first line.** We print the first line ourselves, and the clerk (the BIOS) fills in the rest of the boxes right where we point.

Regions of length 0 are skipped. At most 32 entries fit (`MMAP_MAX`). If the BIOS gives none, stage 2 stops with "the BIOS gave no memory map".

**Also on the sheet:**

- **`mem_lower`**: KiB of memory below 1 MiB. Asked with `int 0x12`.
- **`mem_upper`**: KiB of memory above 1 MiB. Asked with `int 0x15, ax = 0xE801`. It answers in two parts: KiB between 1 MiB and 16 MiB, and the number of 64 KiB blocks above 16 MiB. (Some BIOSes answer in `ax/bx`, some in `cx/dx`. The code handles both.) We convert the blocks to KiB (`shl ebx, 6`) and add. If this call fails, the flag bit for these two fields stays off.

**The sheet itself.** It lives at address `0x5000` and has the layout of `struct multiboot_info` in `include/multiboot.h`. The whole area from `0x5000` up to the end of the map is first wiped to zeros. These are the fields we fill in:

| Field | Byte position | What we put there |
| --- | --- | --- |
| `flags` | 0 | which fields are valid: bit 3 (modules), bit 6 (memory map), bit 9 (boot loader name), plus bit 0 (mem sizes) if E801 worked |
| `mem_lower` | 4 | from `int 0x12` |
| `mem_upper` | 8 | from E801 |
| `mods_count` | 20 | 1 (one module: the RAM disk) |
| `mods_addr` | 24 | `0x5080`, where the module entry sits |
| `mmap_length` | 44 | bytes of map we filled (number of entries times 24) |
| `mmap_addr` | 48 | `0x5100`, where the map sits |
| `boot_loader_name` | 64 | the text "SinOS loader" |

The module entry (`0x5080`) has `mod_start`, `mod_end` (both filled in later, in protected mode, once we know where the RAM disk ends up), and a name text, `/boot/initrd.tar`.

After this, stage 2 prints `  memory map read from the BIOS (E820)`.

### 3. Loading the files: two hops through a buffer

Now stage 2 reads the kernel file and the RAM disk from the disk. There is a problem:

- The BIOS can only read **to addresses below 1 MiB**, but our files must end up **above** 1 MiB.

So every file goes in **two hops**, one **chunk** at a time:

```
   disk --(BIOS int 0x13)--> DISK_BUF at 0x10000 --(our copy loop)--> parking area
                              below 1 MiB
```

- A chunk is **64 sectors** (`CHUNK`) = 32 KiB. The buffer is at `0x10000`.
- The kernel file is parked at **4 MiB** (`0x400000`). The RAM disk is parked at **8 MiB** (`0x800000`).
- After each chunk the code prints **one dot** (`.`), so you can see progress. The kernel (103 sectors) takes 2 chunks (64 + 39): `..`. The RAM disk (60 sectors) takes 1 chunk: `.`.

Real-world picture: **a moving crew with a small truck.** The truck (the BIOS) cannot drive into the top floors. So they unload at the front door (the buffer below 1 MiB), then carry each load upstairs by hand (the copy), and put it in a parking room (4 MiB or 8 MiB) until the real rooms are ready.

The build fails (`%error`) if a file is too big for its parking area.

### 4. Unreal mode: how the copy reaches above 1 MiB

The copy needs 32-bit addresses, but we are in 16-bit real mode, where a segment register only reaches 64 KiB. **Unreal mode** is a trick that fixes this without leaving the BIOS behind.

The CPU keeps a **hidden note** for each segment register: its **limit** (how far it may reach). In real mode the note says 64 KiB. The note is only rewritten when you **load** a segment register while in protected mode. So:

1. Switch protected mode **on** (set bit 0 of `cr0`).
2. Load `ds` and `es` with our flat data segment (number `0x10`, limit 4 GiB).
3. Switch protected mode **off** again.

Real mode now keeps the big limit. The instruction `a32 rep movsb` ("a32" = use the full 32-bit `esi`, `edi`, `ecx`) can reach all memory, and the BIOS still works because we are officially in real mode.

Real-world picture: **a pass that you get from the security desk (protected mode)**. You step out of the building (back to real mode) but the pass in your pocket still opens the big doors.

The code does this **before every copy**, in case a BIOS call reset the notes. It prints `  loading kernel .. ok` and `  loading initrd . ok`.

### 5. The switch to protected mode

**Real mode versus protected mode** (more in the table below): protected mode is 32-bit, can reach 4 GiB, and has memory protection. The BIOS cannot be used in it. So everything that needs the BIOS (A20, memory map, disk reads) was done **first**. This is check question 2.

The switch is four steps:

1. **`cli`**: interrupts off. The BIOS's interrupt handlers are 16-bit code and would crash in 32-bit mode. They stay off until the kernel has built its own interrupt table (Milestone 3).
2. **`lgdt [gdt_desc]`**: tell the CPU where our **GDT** (the table of memory segments, from Milestone 3) is. Ours has three entries: an empty one, a 32-bit code segment (`0x08`), and a 32-bit data segment (`0x10`). Both are **flat**: they start at 0 and cover all 4 GiB. The kernel replaces this GDT with its own soon after it starts.
3. **Set bit 0 of `cr0`** (`PE`, "protection enable").
4. **A far jump** `jmp dword 0x08:pm_start`. It loads `cs` with the 32-bit code segment, and from that instruction on, the CPU reads everything as 32-bit code. After the jump, we set `ds`, `es`, `fs`, `gs` and `ss` to `0x10` and the stack pointer to `0x7C00`.

Stage 2 prints `  entering protected mode, starting the kernel` just before this.

### 6. Unpacking the kernel ELF to 1 MiB

The kernel file is an **ELF** file, the same format as in Milestone 8. Remember: the header lists **LOAD segments**, and each says "copy `filesz` bytes from this place in the file to this address, and make the piece `memsz` bytes long; the extra bytes are the `.bss` and start as zeros".

In Milestone 8 the **kernel** did this for user programs (`proc/elf.c`). Now **stage 2 does the very same job for the kernel itself**. Same idea, in assembly, with no safety net of C.

Steps (the file is parked at `0x400000`):

1. **Check the header**: the magic bytes `7F 'E' 'L' 'F'`, class 1 (32-bit), and a program header size of 32. At least one program header.
2. **For each program header of type LOAD** (skip all others):
   - Check the piece sits at or above 1 MiB (`0x100000`), does not wrap around, and **ends below the parking area at 4 MiB** (or it would overwrite the file we are reading from). Check `filesz` is not bigger than `memsz`. Otherwise stop with an error message.
   - Copy `filesz` bytes from the file to the piece's address (`rep movsb`).
   - Fill the rest (`memsz - filesz` bytes) with **zeros** (`rep stosb`). That is the **`.bss`**.
   - Keep track of the highest address used.
3. If there was no LOAD piece at all, that is an error too.

(The check is the same lesson as Milestone 8: never trust numbers inside a file. Stage 2 checks the addresses, but only for pieces that would collide with memory it uses.)

### 7. Moving the RAM disk behind the kernel

The kernel reads the RAM disk's address from the sheet, so it could sit almost anywhere. We put it **right after the kernel**, on the next 4 KiB border, the way GRUB places a module (the `MB_ALIGN` flag in `boot/boot.asm` asks for a 4 KiB border). That also keeps it inside the first 16 MiB, which the kernel can read directly. So stage 2:

1. Rounds the end of the kernel **up** to the next multiple of 4096 (`add 0xFFF`, then `and 0xFFFFF000`).
2. Checks that the RAM disk would still end below 4 MiB.
3. Writes `mod_start` and `mod_end` into the module entry at `0x5080`.
4. Copies the RAM disk from its parking area (8 MiB) to that place.

For today's kernel this lands at `0x136000`.

### 8. The Multiboot handover

Last, the promise that `boot/boot.asm` relies on. **Multiboot** is a standard that says what a bootloader must hand over to a kernel. Our kernel was written for it (GRUB speaks it). We keep the same promise:

| Register | Value | Meaning |
| --- | --- | --- |
| `eax` | `0x2BADB002` | "a Multiboot loader started you" (so the kernel can trust the next note) |
| `ebx` | `0x5000` | address of the info sheet |

Plus the CPU is in 32-bit protected mode with flat segments, interrupts off, paging off, and A20 on. All of this is true by then.

Then `jmp dword [KERNEL_TMP + 24]`: field 24 of the ELF header is `e_entry`, the address of the kernel's `_start`. `_start` in `boot/boot.asm` pushes `ebx` and `eax` and calls `kernel_main(magic, mbi)`, exactly as with GRUB.

**This is why the kernel did not have to change** (check question 3). It never asked "who are you?". It only checks the magic number in `eax` and reads the sheet through `ebx`. We made a different loader that gives the same answers.

If something goes wrong in protected mode (bad ELF, no room), there is no BIOS, so `pm_fail` writes the message straight to the screen memory at `0xB8000` (white on red, row 12, as in Milestone 1) and to the serial port, then stops.

## Where everything is during boot

| Address | What | Who uses it |
| --- | --- | --- |
| `0x5000` | the Multiboot info sheet | stage 2 writes, kernel reads |
| `0x5080` | the module entry (the RAM disk's start, end, name) | same |
| `0x5100` | the memory map (up to 32 entries of 24 bytes, ends at `0x5400`) | same |
| below `0x7C00` | the stack of stage 1 and stage 2 (grows downward) | both stages |
| `0x7C00` | stage 1 (512 bytes) | the BIOS put it here |
| `0x7E00` | stage 2 (8 KiB) | stage 1 loaded it |
| `0x10000` | the disk buffer (32 KiB) for the BIOS reads | stage 2 |
| `0x100000` (1 MiB) | **the kernel**, unpacked from the ELF | stage 2 writes |
| `0x136000` | **the RAM disk, final place** (next 4 KiB border after the kernel) | stage 2 writes |
| `0x400000` (4 MiB) | parking area: the kernel file, still packed | stage 2 (temporary) |
| `0x800000` (8 MiB) | parking area: the RAM disk before it is moved | stage 2 (temporary) |

The parking areas are **not** protected after the kernel starts. The kernel's own memory manager may use that memory later like any other free RAM.

## Real mode versus protected mode

| | Real mode (stage 1, stage 2 part 1) | Protected mode (stage 2 part 2, kernel) |
| --- | --- | --- |
| Register and instruction size | 16-bit | 32-bit |
| Reach with normal addresses | 1 MiB (segment and offset; with A20 a bit more) | 4 GiB |
| BIOS calls (`int 0x10`, `0x13`, `0x15`, `0x12`) | **yes** | **no**, the BIOS is 16-bit code and would crash |
| Disk reads | yes, through the BIOS | not without our own disk driver |
| Screen output | BIOS `int 0x10` | write to `0xB8000` ourselves |
| Serial port | `out` instruction (works in both) | `out` instruction (works in both) |
| Memory protection | none | yes (segments, later paging) |
| Interrupts | BIOS handlers | only after the kernel builds its own table, so they stay **off** |

Short rule: **ask the BIOS everything you need while you still can, then switch, then never look back.**

## Files added or changed

Added:

- `boot/stage1.asm`: the boot sector (512 bytes).
- `boot/stage2.asm`: the loader (padded to 16 sectors).
- `notes/stretch-bootloader.md`: this note.

Changed:

- `Makefile`: new targets `disk`, `run-own`, `log-own`, `owntest`; new variables `STAGE2_SECTORS` (16) and `DISK_LAYOUT` (the snippet that works out the sector numbers); the build checks that stage 1 is exactly 512 bytes and stage 2 exactly 16 sectors.
- `scripts/shell-test.sh`: it now accepts either a `.iso` (booted as a CD, as before) or a `.img` (booted as a hard disk), so `make owntest` can reuse it.

Kernel: **no change.**

## Real serial log (from `make log-own`)

```
SinOS boot: stage 2
  A20 line is on
  memory map read from the BIOS (E820)
  loading kernel .. ok
  loading initrd . ok
  entering protected mode, starting the kernel
Hello from SinOS - Milestone 8: shell and program loader

GDT loaded.
IDT loaded: 32 CPU exceptions have handlers.
Memory map from GRUB:
  base 0x0  length 0x9FC00  usable
  base 0x9FC00  length 0x400  reserved
  base 0xF0000  length 0x10000  reserved
  base 0x100000  length 0x7EE0000  usable
  base 0x7FE0000  length 0x20000  reserved
  base 0xFFFC0000  length 0x40000  reserved
Physical memory: 32418 frames free of 32639 (126 MiB free)
Module: initrd at physical 0x136000, 30720 bytes (8 frames reserved).
```

**What it shows:**

- **The first six lines are our loader.** Each dot after `loading` is **one 64-sector chunk**: two dots for the kernel, one for the RAM disk.
- **The stage 1 message `SinOS boot: stage 1` is missing.** That is correct: stage 1 prints only to the screen, not to the serial port, and this log is the serial port. (Stage 2 prints to both.)
- **"Memory map from GRUB" is just the kernel's old wording.** The text was never changed, because the kernel was not changed. The map now comes from **our loader** (E820), not from GRUB.
- **The map is the same six regions GRUB reported:** low memory (usable), the BIOS data area (reserved), the BIOS ROM area (reserved), the big block from 1 MiB (usable), a small reserved block at the top of RAM, and the area at `0xFFFC0000` (reserved, where the firmware sits).
- **The RAM disk is at `0x136000`.** With GRUB it sat at `0x137000`, because GRUB leaves one empty page after the kernel. We put it right on the next 4 KiB border, so it is one page lower. Both are valid, since the kernel reads the address from the sheet.
- **The kernel boots to the same place** as before, with the same memory sizes.

## Known limitations and what was NOT tested

Tested (really run, in QEMU 10.2.1 without a window):

- `make disk` builds.
- `make log-own` boots to the kernel (the log above).
- `make owntest` ran the **full shell test** (`help`, `ls`, `mem`, `run hello` twice, `ps`, `run crash`, the refusals, `echo`, `uptime`). Every line matched the GRUB run of `make shelltest`, except: the initrd address, two test frame addresses, and the order of two lines printed by tasks racing each other.
- The RAM disk fingerprint `0xFFFCFB53` is the **same on both** paths, so the RAM disk arrived without one wrong byte.
- `make shelltest` (the GRUB path) **still passes**.

NOT tested:

- **The stage 1 message on the screen.** Sin ran `make run-own` with the QEMU window on Nov 16, 2026: SinOS reached the `sinos> ` prompt and keys typed in the window reached the shell. But the line `SinOS boot: stage 1` flashes by before the kernel clears the screen, so it was **never seen**.
- **The A20 switch-on code.** QEMU's BIOS already has A20 on, so only the check ran, never the two ways of switching it on.
- **Every error path:** disk read failure, no memory map, bad ELF, no room.
- **A real PC**, or any emulator other than QEMU.
- **Booting from USB, floppy or CD.** Only a hard-disk image was tried.
- The **PANIC / DIVZERO / PAGEFAULT** test builds on the new path.
- A kernel or RAM disk **much bigger** than today's.

Limitations (on purpose for now):

- **BIOS only.** No UEFI.
- It needs the BIOS **LBA read extension** (`int 0x13, ah = 0x42`). There is no fallback to the old CHS way of addressing a disk.
- **No partition table and no file system** on the disk. The positions are baked into stage 2 at build time, so stage 2 is rebuilt whenever the kernel or the RAM disk changes size.
- The kernel file and the RAM disk are at most **4 MiB each**, and kernel plus RAM disk must **end below 4 MiB**.
- The machine needs RAM up to at least **12 MiB**, and the loader does **not check the memory map** before using 4 MiB and 8 MiB as parking areas.
- At most **32 memory map entries**.
- **One module only** (the RAM disk).

## How to try it yourself

In WSL, in the project folder:

```
make run-own
```

This builds the disk image if needed and boots it in a QEMU window. What to look for:

- On the screen, first `SinOS boot: stage 1`, then the stage 2 lines (`A20 line is on`, `memory map read from the BIOS (E820)`, `loading kernel .. ok`, `loading initrd . ok`, `entering protected mode, starting the kernel`). They may flash by fast.
- Then SinOS starts exactly as with GRUB, and the `sinos> ` prompt appears. Try `help`, `ls /bin`, `run hello`, `mem`.
- In the terminal you see the serial log (no stage 1 line, as explained above).

Other things to try:

- `make log-own` prints the serial log without a window.
- `make owntest` runs the whole shell test on the new path.
- `make run` still boots through GRUB. Compare the `Module: initrd at physical ...` line in both: `0x137000` with GRUB, `0x136000` with ours.

## My own words (check-question answers)

Not answered yet. These are the three check questions for this stretch goal. Read the note first, then answer in your own words.

1. **Why does the bootloader need two stages instead of one?**
   _(Sin to answer)_
2. **Why must stage 2 read the memory map and the files BEFORE it switches to protected mode?**
   _(Sin to answer)_
3. **What does the kernel get from the loader in eax and ebx, and why did the kernel not have to change when we replaced GRUB?**
   _(Sin to answer)_
