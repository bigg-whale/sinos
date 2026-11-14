# Milestone 4: Memory management and paging (Nov 14, 2026)

## What we did

SinOS now knows how much memory the machine has, and it manages that memory. It keeps a list of which pieces of RAM are free. It switched on **paging**, so every address the CPU uses is now looked up in a table first. It also has its own `malloc` and `free`, called `kmalloc` and `kfree`.

This note is longer than the others on purpose. The milestone was built without a live explanation, so everything you need is written down here. Read it slowly, one section at a time.

## The big idea: physical and virtual memory

**Physical memory** is the real RAM in the machine. Every byte has a real position, like the rooms in a hotel. A **physical address** is a real room number.

**Virtual memory** is a layer of pretend addresses on top. With paging on, every address a program uses is a **virtual address**. The CPU translates it into a physical address before it touches the RAM chips. The kernel writes the translation rules.

Real-world picture: **a hotel keycard**. Your card says "room 5". The front desk decides which real room that is. Another guest also has a card that says "room 5", and the desk sends them to a different real room. Same number on the card, different room behind the door.

This is why one program can't read another program's memory. Its card has no number that leads to the other program's room. Nobody even has to check permission. There is simply no way to name that room.

| Hotel | SinOS |
| --- | --- |
| number on the card | virtual address |
| real room | physical address |
| front desk | the CPU's paging hardware |
| the desk's ledger | the page directory and page tables |
| the manager who writes the ledger | the kernel |

## The three steps

### Step 1: the physical memory manager (PMM)

**The problem.** The kernel has to hand out memory: for page tables, for the heap, later for programs. So it must know which parts of RAM are free. It can't guess, because some addresses are not RAM at all (the screen, the BIOS, hardware).

**Frames.** We cut all of physical memory into pieces of **4 KiB** (4096 bytes). Each piece is a **frame**. Frame 0 is bytes 0 to 4095, frame 1 is bytes 4096 to 8191, and so on. To find the frame of an address, divide by 4096.

**The bitmap.** The PMM keeps one bit per frame. 0 means free, 1 means used.

Real-world picture: **a car park with a light board at the entrance**. Green light = empty bay, red light = taken bay. To find a free bay, look along the board until you see green.

How big is the board? A 32-bit address can point at 4 GiB. 4 GiB divided by 4 KiB is **1,048,576 frames**. One bit each is 1,048,576 bits, which is **128 KiB**. That is small enough for a plain array, so we keep one for the full 4 GiB, even though QEMU only has 128 MB.

**How GRUB tells us what is free.** GRUB leaves two notes in CPU registers before it starts our kernel:

- `eax` holds a magic number, `0x2BADB002`. It means "a proper boot loader started you". We panic if it is wrong.
- `ebx` holds the address of the **Multiboot info structure**: GRUB's report about the machine. It includes the **memory map**, a list of regions: "from this address, this many bytes, of this type". Type 1 means free RAM. Anything else is off limits.

`boot.asm` pushes these two values on the stack, so `kernel_main(magic, mbi)` receives them as normal C arguments. The first argument is pushed last.

One detail that bites everyone: each memory map entry has a `size` field that does **not** count itself. So the next entry starts `size + 4` bytes later.

**What `pmm_init` does:**

1. Mark **every** frame used. Safe default: if we know nothing about a frame, we must not hand it out.
2. Walk the memory map. Mark the frames of type 1 regions free. Ignore anything at or above 4 GiB, because a 32-bit kernel can't use it.
3. Mark some frames used again, because they are in use right now:
   - everything below 1 MiB (BIOS, the screen at `0xB8000`, old PC hardware)
   - our own kernel, from `kernel_start` to `kernel_end` (the linker script gives us these two labels)
   - GRUB's info structure and its memory map

**The functions:**

- `pmm_alloc_frame()` returns the physical address of the **lowest** free frame, or 0 if memory is gone. Frame 0 is never free, so 0 can never be a real answer.
- `pmm_free_frame(addr)` gives a frame back. It panics on a bad address or on a double free.
- `pmm_free_frames()` and `pmm_total_frames()` count frames.

To search fast, the code looks at 32 lights at once. A word of `0xFFFFFFFF` means "all 32 taken", so it skips the whole word in one step.

Why the lowest frame? The low frames are the ones inside the 16 MiB we map one-to-one in step 2. The kernel can always reach them. (More on that below.)

### Step 2: paging

#### Pages, frames, directory, table

- A **page** is a 4 KiB piece of **virtual** addresses. Think: a range of numbers on the cards.
- A **frame** is a 4 KiB piece of **physical** memory. Think: a real room.
- **Mapping** a page means the ledger says "this page leads to that frame".

Pages and frames have the same size. That is the trick that makes the translation simple.

#### Why two levels

One flat ledger with an entry per page would need 1,048,576 entries x 4 bytes = 4 MiB. Too much to keep for every program. So x86 uses two levels, like a library: first the floor directory, then the shelf.

- The **page directory** has 1024 entries. Each one points at a page table.
- A **page table** has 1024 entries. Each one points at one frame.
- Both are exactly 4 KiB (1024 x 4 bytes).
- A table nobody uses doesn't have to exist. Its directory entry is simply empty.

#### How a virtual address is split: 10 + 10 + 12

A 32-bit address has 32 switches (bits). The CPU cuts it into three parts:

```
 31          22 21          12 11            0
+--------------+--------------+---------------+
| directory    | table        | offset        |
| index (10)   | index (10)   | (12 bits)     |
+--------------+--------------+---------------+
```

- **Top 10 bits**: which entry of the page directory (1024 choices).
- **Next 10 bits**: which entry of that page table (1024 choices).
- **Last 12 bits**: which byte inside the 4 KiB frame (4096 choices).

The CPU takes the frame's address from the table entry and adds the offset. The offset goes through untouched.

#### Worked example, with the 8-4-2-1 trick

You already know one hex digit is 4 switches, worth 8, 4, 2, 1 from the left. Let's split the address `0xDEAD0ABC`.

**Step A: write each hex digit as 4 switches.**

| hex digit | D | E | A | D | 0 | A | B | C |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| switches | 1101 | 1110 | 1010 | 1101 | 0000 | 1010 | 1011 | 1100 |

Check the first one: `D` is 13 = 8 + 4 + 1, so the switches are 1 1 0 1. Check `E`: 14 = 8 + 4 + 2, so 1 1 1 0.

**Step B: write all 32 switches in a row.**

`1101 1110 1010 1101 0000 1010 1011 1100`

**Step C: cut at 10, then 10, then 12.**

`1101111010` | `1011010000` | `101010111100`

**Step D: turn each piece back into a number.**

- **Offset** (last 12 bits) is `1010 1011 1100`. That is exactly the last three hex digits: `0xABC`. Handy shortcut: **the offset is always the last 3 hex digits**, because 12 bits is 3 hex digits.
- **Table index** (middle 10 bits) is `1011010000`. Regroup from the right in fours: `10 1101 0000` = `0x2D0` (that is 720).
- **Directory index** (top 10 bits) is `1101111010`. Regroup from the right: `11 0111 1010` = `0x37A` (that is 890).

**So `0xDEAD0ABC` means:** look at entry `0x37A` of the directory. It points to a page table. Look at entry `0x2D0` of that table. It points to a frame. Go to byte `0xABC` inside that frame.

A quick shortcut for the directory index: shift the address right by 22. That is what the code does (`virt >> 22`). For the table index it shifts right by 12 and keeps the last 10 bits (`(virt >> 12) & 0x3FF`).

Nothing is mapped at `0xDEAD0ABC`. Directory entry `0x37A` is empty. That is why our page fault test blows up there (see below).

#### The three special registers

- **CR3**: "the page directory is here". It holds the physical address of the directory. (The shelf where the desk keeps the ledger.)
- **CR0**: a row of control switches. **Bit 31 is the PG bit**. 0 means paging off, 1 means paging on. (Opening the desk for business.)
- **CR2**: after a page fault, it holds the **virtual address** the code was touching. (The room number the guest asked for.)

#### Why we identity-map first

**Identity mapping** means virtual address = physical address. The card that says "room 5" leads to real room 5.

The kernel is running **right now** at addresses like `0x100000`. Its code, its stack, and the screen at `0xB8000` all sit at those places. The moment we set the PG bit, the very next instruction fetch goes through the tables. If those addresses didn't map to themselves, the CPU would look for the next instruction in the wrong place and fault. With identity mapping, turning paging on is invisible. Everything stays where it was. After that we can add **new** mappings, like the heap, whenever we want.

We identity-map the first **16 MiB**. One page table covers 1024 pages x 4 KiB = 4 MiB, so that takes **4 page tables**. All of them are present and writable.

#### Page 0 is left unmapped on purpose

In C, a `NULL` pointer is address 0. If page 0 is not mapped, using a `NULL` pointer causes a page fault straight away, instead of quietly reading garbage. A loud bug is better than a silent one.

#### The functions

- `paging_init()` builds the directory and tables, loads CR3, sets the PG bit in CR0, and installs the page fault handler.
- `paging_map(virt, phys, flags)` says "virtual address `virt` now leads to physical `phys`". If that part of the address space has no page table yet, it takes a free frame from the PMM and zeroes it to make one.
- `paging_unmap(virt)` removes a mapping and runs `invlpg`. The CPU keeps a small notebook of recent look-ups (the **TLB**) to be quick, and `invlpg` tears out the old answer for one page.
- `paging_get_phys(virt)` does the look-up in software and returns the physical address, or 0 if unmapped.
- The flags are `PAGE_PRESENT` (0x1), `PAGE_WRITE` (0x2) and `PAGE_USER` (0x4). They live in the low 12 bits of each table entry. Those bits are free because every frame address is a multiple of 4096, so its last 12 bits are always zero.

**A known limitation.** To fill a brand new page table with zeros, `paging_map` touches the new frame by its physical address. That only works because the PMM hands out the lowest free frames, which sit inside the identity-mapped 16 MiB. If memory use ever grows beyond that, it would fail. The code checks and panics with a clear message instead of failing mysteriously. A grown-up kernel would map the new table somewhere first.

#### The page fault handler

A **page fault** is exception 14. The CPU raises it when a look-up fails. For this we added `isr_install_handler(n, handler)` to `idt.c`, so a single exception can have its own C function. Exceptions without one still panic as before.

The handler reads CR2 (the address touched) and decodes the **error code** the CPU pushed:

| bit | 0 means | 1 means |
| --- | --- | --- |
| bit 0 | the page was **not present** (nothing mapped) | the page was there, but a rule was broken (**protection**) |
| bit 1 | it was a **read** | it was a **write** |
| bit 2 | it happened in **kernel** mode | it happened in **user** mode |

Then it panics with the exact address and the address of the instruction that did it.

**Is a page fault always a bug?** No. Real operating systems use page faults on purpose. For example, when memory is pushed out to disk (the Windows pagefile), the page is marked "not present". When a program touches it, the fault tells the kernel "bring that page back from disk", and then the program carries on, never knowing. SinOS doesn't do any of that yet, so every fault of ours is fatal.

### Step 3: the heap (`kmalloc` and `kfree`)

**The problem.** The PMM hands out 4 KiB frames. Real code wants small, odd amounts: 20 bytes, 300 bytes. We need a manager that cuts big pieces into small ones, remembers who has what, and takes pieces back.

Real-world picture: **a cloakroom with one long rail**. Guests hand in coats of different sizes, and each coat takes a stretch of rail. When a guest leaves, that stretch becomes free. A new coat goes into a free stretch that is long enough. If the free stretch is much longer than the coat, we use only the part we need.

**Where it lives.** The heap starts at virtual address `0xD0000000` and grows upward. It takes frames from `pmm_alloc_frame()` and maps them one page at a time with `paging_map()`. This is the first time a virtual address is clearly different from the physical one behind it.

**The design: a chain of blocks.** Every block starts with a small **header** (16 bytes), then the usable memory:

```
+--------+----------------+--------+-------------+--------+---------+
| header | your 104 bytes | header | 200 bytes   | header | free .. |
+--------+----------------+--------+-------------+--------+---------+
  block A (used)           block B (used)          block C (free)
```

The header holds:

- **magic**: a fixed secret number (`0xB10C4EAD`). If it is wrong, the pointer is bad or something overwrote the header.
- **size**: how many usable bytes follow.
- **free**: 1 if free, 0 if handed out.
- **next**: where the next block's header is.

**Why store the size in front of the block?** `kfree(p)` is only given an address. It is never told the size. Like handing back a coat: the cloakroom must work out how much rail it used. So the size is written just **in front** of the memory we give out. `kfree` steps back one header from `p` and reads it. **This is what `kmalloc` has to track to make `kfree` work.**

**`kmalloc(size)`:**

1. **Round up** to a multiple of 8, so every block stays neatly aligned.
2. **First fit.** Walk the chain from the start and take the **first** free block that is big enough. Simple and quick enough. (Best fit looks for the tightest block, which is slower.)
3. **Split.** If the block is much bigger than needed, cut it in two. The first part is ours. The rest becomes a new free block with its own header. Otherwise a 200-byte coat would hog a 4000-byte stretch.
4. **Grow.** If nothing fits, take one more frame, map it at the end of the heap, and try again. It returns 0 only if physical memory has run out.

**`kfree(ptr)`:**

1. `kfree(0)` does nothing, like the real `free`.
2. Step back to the header. Check the magic number. A wrong magic or an address outside the heap means a bad pointer: **panic** with a clear message. A block already marked free means a **double free**: panic.
3. Mark the block free.
4. **Merge** with free neighbours.

**Fragmentation, and why we merge.** Imagine a car park with 10 free bays, but every other bay holds a car. Ten bays are free, yet a bus can't park, because no two free bays touch. Memory crumbles into small useless free pieces the same way. That is **fragmentation**. We can't move used blocks, because the code that owns them holds their addresses. So the main defence is to **merge** free blocks that touch, so a free stretch becomes long again.

## Files added

- `include/multiboot.h`: the layout of GRUB's report and of one memory map entry.
- `mm/pmm.c` and `include/pmm.h`: the physical memory manager (the car park light board).
- `mm/paging.c` and `include/paging.h`: page directory and tables, the switch-on, and the page fault handler (the hotel front desk).
- `mm/heap.c` and `include/heap.h`: `kmalloc` and `kfree` (the cloakroom).

## Files changed

- `boot/boot.asm`: pushes GRUB's two notes (`eax`, `ebx`) before calling `kernel_main`.
- `linker.ld`: new labels `kernel_start` and `kernel_end`.
- `kernel/kernel.c`: new `kernel_main(magic, mbi)`, the new start-up order, the three self-tests. The two "CS before/after" lines are gone, to keep the log short.
- `kernel/idt.c` and `include/idt.h`: `isr_install_handler()`, so one exception can have its own handler.
- `Makefile` and `.gitignore`: the new `mm/` files, and the new `PAGEFAULT_TEST` build.

## Start-up order now

serial, screen, banner, GDT, IDT, PMM, paging, heap (with its test), PIC, timer, keyboard, `sti`, prompt, sleep loop. Memory comes right after the IDT: paging needs the PMM for new page tables, the heap needs both, and the IDT must come first so a mistake gives a readable error instead of a reboot.

## New Makefile commands

- `make PAGEFAULT_TEST=1 run`: boots a version that writes to the unmapped address `0xDEAD0000` on purpose, to show the page fault screen. It builds into its own folder (`build-pagefault`) and its own `sinos-pagefault.iso`, so it never mixes with the normal build.

## How we know it works

All of these numbers come from the real serial log.

**The memory map GRUB gave us (QEMU, 128 MB):**

- `0x0`, length `0x9FC00`: usable (the first 640 KB)
- `0x9FC00`, length `0x400`: reserved
- `0xF0000`, length `0x10000`: reserved (BIOS)
- `0x100000`, length `0x7EE0000`: usable (the big block, 1 MiB up to just under 128 MiB)
- `0x7FE0000`, length `0x20000`: reserved
- `0xFFFC0000`, length `0x40000`: reserved (top of the 4 GiB space, firmware)

**The PMM summary:** `Physical memory: 32433 frames free of 32639 (126 MiB free)`.

Let's check it by hand. The big region is `0x7EE0000` bytes. Divided by 4096 that is `0x7EE0` = 32,480 frames. The first region is `0x9FC00` bytes, which is 159 whole frames (the last half frame doesn't count). 32,480 + 159 = **32,639**. That is the "total". Of those, 206 are used: 159 below 1 MiB plus 47 for the kernel image (`0x100000` up to `0x12F000`, which is 47 frames; most of it is the 128 KiB bitmap). 32,639 - 206 = **32,433** free. The numbers match.

**The PMM self-test:** the first two free frames were `0x12F000` and `0x130000`. That is the first frame after the kernel, then the next one. It proves "lowest free frame first", and that the kernel and everything below 1 MiB was correctly marked used. After freeing both, the count was back at 32433 (`OK`).

**The paging self-test:**

- `virtual 0xE0000000 -> physical 0x12F000`. The virtual address is **not** the same as the physical one. That is the whole point of paging.
- We wrote `0xCAFEBABE` through the virtual address and read it back through the physical address (which is identity-mapped): the same value. Two different "cards" lead to the same room.
- After `paging_unmap`, `paging_get_phys` gave `0x0` ("nothing there").

**The page fault test** (`make PAGEFAULT_TEST=1 log`) ended with:

```
CPU exception 14: Page fault
The code touched address 0xDEAD0000
That was a WRITE, in kernel mode, and the page was NOT present (nothing is mapped there)
The instruction that did it is at address 0x1001B3
(error code 0x2)
```

Error code `0x2` is `010` in switches: bit 0 = 0 (not present), bit 1 = 1 (write), bit 2 = 0 (kernel). That matches the message. The address `0xDEAD0000` is the one we wrote to. Instead of a silent reboot, we got an explanation.

**The heap self-test:**

- `Heap ready at 0xD0000000 (4080 bytes free)`. One page is 4096 bytes. The 16-byte header takes some, so 4096 - 16 = 4080.
- `a=0xD0000010 b=0xD0000088 c=0xD0000160`. `a` starts at `0x10` because the first header takes 16 bytes. We asked for 100 bytes, which rounds up to 104 (`0x68`). So `b` is at `0x10 + 0x68 + 0x10 (next header) = 0x88`. We asked for 200 (`0xC8`), so `c` is at `0x88 + 0xC8 + 0x10 = 0x160`. The addresses add up exactly.
- We freed `b` and asked for 200 bytes again. `d` got `0xD0000088`, the **same address as `b`**. First fit found the hole `b` left, and reused it.
- Used bytes before freeing everything: `608` (104 + 200 + 304, where 300 rounds up to 304). After freeing everything: `0` used, `4080` free. So merging glued the blocks back into one big free block.
- A 10,000-byte request is bigger than one page. The heap grew by **2 frames**, we wrote to the first byte (`0x11`) and the last byte (`0x22`) and read them back, then freed it. Used bytes went back to 0.

**Older things still work:**

- The timer lines still show: `Timer: 1 second of uptime (100 ticks)`.
- `make DIVZERO_TEST=1 log` still ends in `CPU exception 0: Divide error (divide by zero)`, and `make PANIC_TEST=1 log` still shows the test panic.
- Keyboard test: the keys `h`, `i`, Shift+`h`, Shift+`1`, Caps Lock, `a`, Shift+`a`, Caps Lock, Space, `x`, Backspace and Enter gave `hiH!Aa x`, then a backspace character, then a new line.
- The clean build gave 0 warnings.

## My own words (check-question answers)

Not answered yet. These are the four check questions for Milestone 4. Read the note first, then answer in your own words.

1. **What's the difference between a virtual and a physical address?**
   _(Sin to answer)_
2. **Using the hotel picture, why can't two programs read each other's memory?**
   _(Sin to answer)_
3. **Is a page fault always a bug? (Hint: Windows' pagefile.)**
   _(Sin to answer)_
4. **What does `kmalloc` have to track to make `kfree` work?**
   _(Sin to answer)_
