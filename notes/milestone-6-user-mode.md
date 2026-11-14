# Milestone 6: User mode and system calls (Nov 14, 2026)

## What we did

SinOS programs now run in **ring 3**, the low-privilege mode of the CPU. In ring 3 a program cannot touch the screen, the timer, the interrupt switch or kernel memory. If it tries, the CPU stops it, and the kernel ends that one program. To get anything done, a program must ask the kernel through a **system call** (`int 0x80`). We built the door (the system call), the guards (page protection and instruction protection), and five small test programs that try both good and bad things.

This note is longer than the others on purpose. The milestone was built without a live explanation, so everything you need is written down here. Read it slowly, one section at a time.

## The big idea: protection

Until now, every piece of code in SinOS could do anything. One bug in one task could overwrite the kernel, switch off the timer, or write garbage on the screen. Real programs (your browser, a game, a downloaded file) must not be trusted like that. The kernel needs a way to say: "you may compute, but you may not touch the hardware or my memory."

Real-world picture: **a bank**. Customers walk into the hall, but they cannot walk into the vault. When a customer wants something, he goes to the **counter** and hands over a slip. The **teller** reads the slip, checks it, and does the job inside. The customer never touches the money himself. And a good teller does not believe everything on the slip.

| Bank | SinOS |
| --- | --- |
| a customer in the hall | a program in **ring 3** |
| the staff area and the vault | the kernel in **ring 0**, and its memory |
| the locked doors to the vault | the CPU's protection rules (page bits, forbidden instructions) |
| the counter window | the system call, `int 0x80` |
| the slip with a request on it | the registers: `eax` = which call, `ebx`/`ecx`/`edx` = details |
| the teller | `syscall_dispatch` in `proc/syscall.c` |
| the teller checking the slip ("is this account really yours?") | `paging_user_ok` checking a pointer |
| the answer the teller hands back | the result in `eax` |
| a customer who tries to climb into the vault and is escorted out | a program that causes an exception and is killed |
| a customer who writes a fake slip to trick the teller | the `trick` program |

## Rings 0 and 3

An x86 CPU has four privilege levels called **rings**, numbered 0 to 3. Ring 0 is the most powerful. Ring 3 is the least. Real systems use only two of them, and so do we.

- **Ring 0** (the kernel): may do everything.
- **Ring 3** (user programs): may only do ordinary work: add numbers, read and write its own memory, call the kernel.

What ring 3 may **not** do:

- **Privileged instructions.** Examples: `cli` (switch interrupts off), `sti`, `hlt`, `in` and `out` (talk to hardware ports). If ring 3 runs one, the CPU raises a **general protection fault** (exception 13).
- **Touch kernel-only pages.** A page in memory can be marked "ring 3 may not use this". If ring 3 touches it, the CPU raises a **page fault** (exception 14).

**How does the CPU know which ring it is in?** It looks at the **low 2 bits of the CS register** (the code segment register). `00` is ring 0. `11` is ring 3. So `0x08` is ring 0 (the kernel code segment), and `0x1B` is ring 3 (user code `0x18` plus 3). There is no separate "ring" variable. The ring is part of CS. The kernel uses this too: `from_user(r)` in `include/idt.h` looks at the saved CS of an interrupted program and says "this came from ring 3" if the low 2 bits are `11`.

Picture: **a badge colour on your jacket**. The guards at every door just look at the colour. A red badge (00) goes everywhere. A green badge (11) only goes to the hall.

## The GDT grew from 3 to 6 entries

The **GDT** (from Milestone 3) is the CPU's list of memory segments. It had three lines: null, kernel code, kernel data. Now it has six. Each line is 8 bytes, so the **selector** (the offset of the line) goes up by 8 each time.

| Selector | What | Ring |
| --- | --- | --- |
| `0x00` | null (the CPU insists on it) | - |
| `0x08` | kernel code | 0 |
| `0x10` | kernel data | 0 |
| `0x18` | user code | 3 |
| `0x20` | user data | 3 |
| `0x28` | the TSS (see below) | - |

The user code and data lines still cover all 4 GB, exactly like the kernel ones. The segments do **not** protect anything here. The protection comes from the page bits (next section). The segments are only there so that "ring 3" has a name the CPU understands.

**Used with a ring added.** When a ring-3 program names a selector, it adds 3 to say "I am ring 3". So user code is used as `0x18 + 3 = 0x1B`, and user data as `0x20 + 3 = 0x23`. These two constants are `GDT_USER_CODE` and `GDT_USER_DATA` in `include/gdt.h`.

### The access bytes, in switches

The **access byte** of a GDT line tells the CPU who may use it. Read it as eight switches, in two groups of four, with the values 8 4 2 1:

```
   0x9A  =  1001 1010   kernel code: present, ring 00, code, readable
   0x92  =  1001 0010   kernel data: present, ring 00, data, writable

   0xFA  =  1111 1010   user code:   present, ring 11, code, readable
   0xF2  =  1111 0010   user data:   present, ring 11, data, writable
```

Look at `0x9A` and `0xFA`. Only **two switches** changed: the two "ring" switches went from `00` to `11` (the `1001` became `1111`). Everything else is the same. The same goes for `0x92` and `0xF2`. That is all "user" means in the GDT: the same segment with the ring bits set to 3.

The TSS line has access `0x89`: present, ring 0, "this is a 32-bit TSS" (not code or data).

## Two protections that work together

Ring 3 is held back by two different things. Both are needed.

### (a) Pages: the `PAGE_USER` bit

Every page-table entry has a switch called **`PAGE_USER`**. If it is **off**, only ring 0 may use that page. If it is **on**, ring 3 may use it too. (Paging itself is from Milestone 4.)

Two details matter:

1. **The CPU checks the bit at BOTH levels.** The page directory entry and the page table entry must both have `PAGE_USER` on. If either one says "kernel only", ring 3 is refused. Picture: **a building and a room**. You need a key for the building door and a key for the room door. In `paging_map` the line `page_directory[dir_index] |= flags & PAGE_USER;` turns on the directory-level switch when a user page is mapped into that part of memory. The other pages of the same table stay closed, because their own table entries still have the switch off.
2. **Only two kinds of pages are open to ring 3.**
   - The **`.user` area**, from `0x106000` to `0x107000`: where the five test programs live. The kernel opens it with `paging_make_user`, which adds `PAGE_USER` to those pages at both levels.
   - Each task's **user stack page** (more below), mapped with `PAGE_WRITE | PAGE_USER`.

   Everything else (kernel code, kernel data, the heap, the screen at `0xB8000`) stays kernel-only.

### (b) Instructions: IOPL 0

The page bit stops ring 3 from reaching **memory**. But `cli` and `out` are not memory accesses. They are instructions. The CPU decides who may run them with the **IOPL** (I/O privilege level), a 2-bit field inside the `eflags` register. We start every program with `eflags = 0x202`. Bit 9 (value `0x200`) means "interrupts on". Bit 1 (value `0x002`) is a bit that must always be 1. The IOPL bits are 0. With IOPL 0, ring 3 may not run `cli`, `sti`, `in` or `out`. The CPU raises exception 13 if it tries.

Why is `cli` so dangerous? If a program could switch interrupts off, the timer could never take the CPU back. That program would run forever and no other task would get a turn. So blocking `cli` is what keeps preemption working.

## The TSS: a stack the kernel can trust

Here is a problem. A timer tick arrives while a ring-3 program is running. The CPU must save `eip`, `cs` and a few more values somewhere, so it needs a stack. But which one? The program's own stack? **No.** The program controls `esp`. It could point `esp` into kernel memory, or at an address that does not exist. If the CPU saved values there, the program could corrupt the kernel, or crash it.

So the CPU needs a stack that only the kernel chose. It finds it in the **TSS** (task state segment). This is an old CPU feature with many fields. We use exactly **two**:

- `ss0`: the stack segment to use in ring 0. We set it to `0x10` (kernel data).
- `esp0`: the stack pointer to use in ring 0. This is the **top of the current task's kernel stack**.

Picture: **an emergency phone at the bank**. If a customer starts a fight in the hall, the guard does not use the customer's phone. He uses the bank's own phone on the wall. The TSS is the sign that says where that phone is.

Steps:

1. `gdt_init` builds the TSS in memory and puts its address in GDT line 5 (`0x28`).
2. `ltr` (load task register) tells the CPU: "your TSS is selector `0x28`." This is the last instruction in `gdt_init`.
3. **On every task switch**, `schedule()` calls `tss_set_kernel_stack(next->stack + TASK_STACK_SIZE)`. That points `esp0` at the **top** of the next task's kernel stack. The top is right because while a task runs in ring 3, its kernel stack is empty. Task 0 has no kernel stack of ours and never runs in ring 3, so it is skipped (`if (next->stack)`).

`iomap_base` is set to the size of the TSS, which means "there is no I/O permission map". So ring 3 may use **no** I/O port at all.

### Each ring-3 task has TWO stacks

| | User stack | Kernel stack |
| --- | --- | --- |
| Used when | the program runs in ring 3 | the kernel works for the program (interrupts, system calls) |
| Size | one 4 KiB page | 8192 bytes (`TASK_STACK_SIZE`, from `kmalloc`, as in Milestone 5) |
| Where | virtual address `0xB0000000 + id * 0x2000` | anywhere on the heap |
| Open to ring 3? | yes (`PAGE_USER`) | no |

The user stacks are `0x2000` (two pages) apart. Only the first page of each pair is mapped. The second page is left **unmapped on purpose**, as a **guard page**. If a stack grows too far, it hits the guard and gets a page fault, instead of silently writing into the next task's stack. Picture: **an empty parking space between two cars** so that a careless door cannot hit the neighbour.

The user stack page is taken fresh from the physical memory manager (`pmm_alloc_frame`) and **wiped to zeros** before the program starts, so the program cannot read old data that was in that frame before.

## Getting into ring 3

How do you go from ring 0 down to ring 3? There is **no "go to ring 3" instruction**. The CPU only lowers the ring when it **returns from an interrupt** with `iret`. So we use a trick: we **pretend** we are returning from an interrupt that cut into a ring-3 program. We build a fake interrupt frame by hand, and then run `iret`.

When a real interrupt hits ring-3 code, the CPU pushes five values (in this order). `iret` pops them (in the reverse order) and resumes the program. In `enter_user_mode` (`proc/usermode.asm`) we push five values we made up:

```
   higher addresses
   +----------------------------+
   | ss     = 0x23              |  <- pushed first: the user data segment
   +----------------------------+
   | esp    = top of the        |  <- the program's own stack
   |          user stack page   |
   +----------------------------+
   | eflags = 0x202             |  <- interrupts on, IOPL 0
   +----------------------------+
   | cs     = 0x1B              |  <- the user code segment (ring 3!)
   +----------------------------+
   | eip    = program entry     |  <- pushed last: where it starts
   +----------------------------+  <- esp points here; iret pops from here
   lower addresses
```

`iret` pops `eip`, `cs`, `eflags`. Because the new `cs` has ring 3, the CPU also pops `esp` and `ss`, and from this instruction on we are in ring 3, at the first instruction of the program, on the user stack.

Two safety steps before the `iret`:

- The segment registers `ds`, `es`, `fs`, `gs` are set to `0x23`.
- All the general registers (`eax`, `ebx`, `ecx`, `edx`, `esi`, `edi`, `ebp`) are **set to zero**, so the program does not receive any leftover kernel value.

Who calls `enter_user_mode`? The trampoline from Milestone 5. `task_trampoline` checks `if (current->user_entry)`. If yes, it calls `enter_user_mode(user_entry, user_stack + 4096)` and never returns. The `+ 4096` is because a stack grows downwards: the program starts at the **top** of its page. A kernel task (like the "kernel counter") has `user_entry == 0`, so it takes the old path: `sti`, run `entry()`, `task_exit()`.

We do not need `sti` for a ring-3 task. The `0x202` in the fake frame already turns interrupts on when `iret` loads it.

## System calls

A **system call** is how a ring-3 program asks the kernel to do something. On x86 it is done with the instruction **`int 0x80`** ("software interrupt number 128"). It works like the interrupts from Milestone 3, but the program triggers it on purpose.

### Why line 128 is special: 0xEE and 0x8E

Each line of the IDT has a **type byte**. Two values matter here:

```
   0x8E = 1000 1110   present, ring 0 may trigger it, 32-bit interrupt gate
   0xEE = 1110 1110   present, RING 3 may trigger it, 32-bit interrupt gate
```

Only the two ring switches differ (`00` and `11`), the same trick as in the GDT. Lines 0 to 47 use `0x8E`. **Only line 128 uses `0xEE`.**

Why does that matter? If a ring-3 program runs `int 32` (the timer's line), the CPU checks the line's ring. It is `00`, so the CPU refuses and raises a general protection fault. The program is killed. So a program **cannot fake a timer tick** or fake a page fault. The system call line is the only one that is open to it. Picture: **a building with 256 doors, and only door 128 is unlocked for customers**.

### The calling convention (the rules for the slip)

- `eax` = the system call number
- `ebx`, `ecx`, `edx` = up to three arguments
- the answer comes back in `eax`

The kernel writes the answer by changing `r->eax` in the saved registers. When `isr_common` later pops all registers and runs `iret`, the program finds the answer in `eax`.

### The four system calls

| Number | Name | Arguments | What it does | Answer |
| --- | --- | --- | --- | --- |
| 0 | `exit` | `ebx` = exit code | prints `[Task N 'name' exited with code C]`, ends the task | never returns |
| 1 | `write` | `ebx` = text address, `ecx` = length | prints the text on the screen and serial port | the length, or `-1` if the text is not in the program's memory |
| 2 | `sleep` | `ebx` = milliseconds | the task sleeps (other tasks run) | 0 |
| 3 | `getpid` | none | gives the task's id number | the id |

An unknown number gives `-1` (this was not tested, see the end).

The program side is in `user/user.h`: a small function `syscall(number, a, b, c)` that puts the values in the right registers with a bit of inline assembly and runs `int $0x80`. On top of it sit `sys_exit`, `sys_write`, `sys_sleep` and `sys_getpid`. The macro `print("text")` is `sys_write` with the length worked out by `sizeof`.

### One `write` call, step by step

This is the walk-through for check question 2. We follow `print("Hello from ring 3! I am task ")` in `user_hello`.

1. **The wrapper (ring 3).** `print` calls `sys_write(text, length)` in `user/user.h`. That calls `syscall(SYS_WRITE, text, length, 0)`. The compiler puts `1` in `eax`, the text address in `ebx`, the length in `ecx`, and runs `int $0x80`.
2. **The CPU takes over.** It sees `int 0x80`, finds IDT line 128, and checks that the line is open to ring 3 (type `0xEE`, so yes). Then it **switches to ring 0** and loads `esp` from the TSS (`esp0`), so it is now on this task's **kernel stack**. On that stack it pushes `ss`, `esp`, `eflags`, `cs`, `eip` (the program's values, so it can come back later).
3. **`isr128`** (in `kernel/isr.asm`) pushes a fake error code `0` and the number `128`, and jumps to `isr_common`.
4. **`isr_common`** runs `pusha` (all general registers) and pushes `ds`, `es`, `fs`, `gs`. Then it loads the **kernel data segment** `0x10` into the four segment registers, because the program had its own `0x23` in them. Then it calls `isr_handler` with a pointer to the saved registers.
5. **`isr_handler`** (in `kernel/idt.c`) sees `int_no == 128` and calls `syscall_dispatch(r)`.
6. **`syscall_dispatch`** (in `proc/syscall.c`) reads `r->eax`. It is `1`, so it calls `sys_write(r->ebx, r->ecx)`.
7. **`sys_write` checks the pointer.** It cuts the length to at most 1024. Then it calls `paging_user_ok(text, len)`: is **every byte** of the text in a page that ring 3 may use? If not, it returns `-1` and prints nothing.
8. **The kernel does the work.** The text passed the check, so `sys_write` calls `kprintf("%c", ...)` for each character. The text appears on the screen and the serial port.
9. **The answer.** `sys_write` returns the length. `syscall_dispatch` stores it with `r->eax = ...`.
10. **Back out.** `isr_handler` returns to `isr_common`. It pops `gs`, `fs`, `es`, `ds`, runs `popa` (which puts our new `eax` into the real `eax`), drops the number and error code, and runs **`iret`**.
11. **Ring 3 again.** `iret` pops `eip`, `cs`, `eflags`, `esp`, `ss`. Because `cs` is ring 3, the CPU drops back to ring 3 on the user stack. The program continues right after the `int $0x80` and finds the length in `eax`.

System calls run with interrupts **off**, because the line is an interrupt gate. So the timer cannot cut a system call in half. This is also why `write` is capped at 1024 characters: it keeps the time with interrupts off short.

The `sleep` call is a special case: `task_sleep` switches to another task **inside** the system call, on this task's kernel stack. When the task wakes up, it continues right there, finishes `isr_common`, and `iret`s back into the program. Each task has its own kernel stack, so this works without trouble.

## Never trust a pointer from a program

Look at step 7 again. Why check the pointer at all?

The `write` call gets an **address** from the program. An address is just a number. The program can send **any** number. For example `0x100000`, which is where the kernel itself starts.

Now think about who does the reading. The **program** is not allowed to read kernel memory. But the **kernel** is. If the kernel used the address without checking, the kernel would read its own secret memory and print it for the program. The program would get something it could not get itself. It borrowed the kernel's power.

Picture: **a customer writes on a slip "please read me the number on the safe's door", and a sleepy teller walks into the vault and reads it out loud.**

That is what the `trick` program tries:

```c
int answer = sys_write((const char *)0x100000, 16);
```

`paging_user_ok` stops it. It walks every page that the range touches and checks, **the same way the CPU would for a ring-3 program**, that the page is present and has `PAGE_USER` at both levels. Kernel memory has no `PAGE_USER`, so the answer is no, and `write` returns `-1`. It also rejects a range that wraps round the end of memory (`addr + len` smaller than `addr`), so a huge length cannot be used to fool the check.

### Connection to privilege escalation (cybersecurity)

**Privilege escalation** means: a program or user with low rights gets something done that needs high rights. A very common way is **not** to break the CPU. It is to find a place where the kernel does work **for** the low-rights program and does **not check** the request well enough. A missing pointer check, a length that is too big, a number that wraps round: these are real kernel bugs. Attackers use them to read kernel memory, write to it, or run their own code in ring 0. Then they are no longer a normal user. They own the machine.

So the rule that follows is: **everything that crosses from ring 3 to ring 0 is untrusted input.** The system call door is the most important place to check. That idea is the heart of defensive kernel design, and it is why `sys_write` starts with a check and not with the work.

## Killing a misbehaving program

What happens when a ring-3 program does something forbidden, like `cli` or writing to a kernel page? The CPU raises an **exception** (13 or 14). The kernel has to decide: whose fault is it?

In `isr_handler` (`kernel/idt.c`) there is a new rule, placed before the old exception handling:

- If the exception number is below 32 **and** `from_user(r)` is true (the saved CS says ring 3), then it is the **program's** fault. The kernel prints a message such as `[Task 5 'cli' killed: CPU exception 13: General protection fault, at address 0x1061BA]` and calls `task_exit()`. **Only that task** ends. The scheduler moves on to the others. For a page fault it also prints the address the program touched (read from `cr2`) and whether it was a read or a write.
- If the same exception happens in **ring 0**, it is a bug in the kernel itself. That still **panics** as before (the old code below).

Picture: **a customer who tries to climb into the vault is escorted out. But if the bank's own cashier falls through the floor, the bank closes for the day and calls someone.**

`task_exit` marks the task `TASK_DEAD` and never returns. Later, task 0 calls `task_reap()`. It frees the task's kernel stack, its `struct task`, and now also its **user stack frame**: it looks up the frame with `paging_get_phys`, removes the page with `paging_unmap`, and gives the frame back with `pmm_free_frame`.

Why can `task_reap` free these safely? The dead task is not running, so nobody stands on its stacks. (Same reason as in Milestone 5: you cannot saw off the branch you sit on.)

## Where the programs live for now

The five programs are in `user/programs.c`. They are **compiled into the kernel file**, but `linker.ld` places them in their **own section** called `.user`:

- The `.user` section is **page aligned** (`ALIGN(4K)`), and it holds the programs' code **and** data together (`.text`, `.rodata`, `.data`, `.bss`).
- The linker gives us two labels: `user_start` and `user_end`. In our build they are `0x106000` and `0x107000`. The kernel prints them at boot.
- The lines above and below use `EXCLUDE_FILE(*user/*.o)`, which means "everything **except** the files from the `user/` folder". That keeps the kernel's own code and data out of the open area.
- `kernel_main` runs `paging_make_user(user_start, user_end)`. That adds `PAGE_USER` to exactly those pages.

**Why must programs be in whole pages of their own?** Because `PAGE_USER` works per page. If a user program shared a page with kernel code, either the program could not run or the kernel code would be open to ring 3.

**The programs cannot call kernel functions.** For example, they cannot call `kprintf`. The kernel's code pages are not open to ring 3, so such a call would be a page fault. That is why `user.h` only offers system calls. A program prints numbers by turning them into digit characters itself (`print_number` in `user/programs.c`).

**This is temporary.** In Milestone 8 we will load real, separate program files instead of compiling them into the kernel.

## The five demo programs

| Program | What it does | What it proves |
| --- | --- | --- |
| `hello` | The good citizen. Gets its id with `getpid`, prints with `write`, sleeps 300 ms three times with `sleep`, ends with `exit(0)`. | The system calls work, and a ring-3 task can sleep and wake. |
| `cli` | Runs the forbidden instruction `cli`. | Ring 3 cannot switch interrupts off. The CPU raises exception 13 and the kernel kills the program. |
| `poke` | Writes straight to the screen memory at `0xB8000`. | A kernel-only page is closed to ring 3. The CPU raises exception 14 and the kernel kills the program. |
| `trick` | Asks `write` to print 16 bytes from `0x100000` (inside the kernel). | The kernel checks pointers. `write` returns `-1` and nothing leaks. |
| `spin` | Counts to 30 million and never asks the kernel for anything. | The timer can take the CPU away from a ring-3 program (preemption works in ring 3 too). That needs the TSS to be right. |

## Files added

- `include/syscall.h`: the vector (`0x80`), the four system call numbers, and the declaration of `syscall_dispatch`. It is shared: the user programs include it too, but only for the numbers (`SINOS_USER_PROGRAM` hides the kernel part).
- `proc/syscall.c`: the teller. `syscall_dispatch` and `sys_write` (with the pointer check and the 1024 cap).
- `proc/usermode.asm`: `enter_user_mode`, which builds the fake interrupt frame and runs `iret`.
- `user/user.h`: what a ring-3 program may use: the `syscall` wrapper, `sys_exit`, `sys_write`, `sys_sleep`, `sys_getpid`, and `print`.
- `user/programs.c`: the five demo programs.

## Files changed

- `kernel/gdt.c`: the GDT has 6 entries (user code `0xFA`, user data `0xF2`, TSS `0x89`). New `struct tss`, `tss_set_kernel_stack`, and `ltr` at the end of `gdt_init`.
- `include/gdt.h`: new constants `GDT_USER_CODE` (`0x1B`), `GDT_USER_DATA` (`0x23`), `GDT_TSS` (`0x28`), and the declaration of `tss_set_kernel_stack`.- `kernel/idt.c`: `idt_set_entry` takes a type byte. Line 128 uses `0xEE`, all others `0x8E`. `isr_handler` sends interrupt 128 to `syscall_dispatch`, and kills the task on an exception that came from ring 3.
- `include/idt.h`: `struct registers` got `user_esp` and `user_ss` (pushed by the CPU only when the interrupt came from ring 3). New helper `from_user(r)`.
- `kernel/isr.asm`: new stub `isr128`, which pushes a fake error code and the number 128 and jumps to `isr_common`. `isr_common` itself was not changed in a way that matters: it already loaded the kernel data segments.
- `mm/paging.c`: `paging_map` now also turns on `PAGE_USER` in the directory entry. New functions `paging_make_user` and `paging_user_ok`.
- `include/paging.h`: declarations of `paging_make_user` and `paging_user_ok`.
- `proc/task.c`: new `task_create_user` (shared code in `task_new`). It allocates and wipes the user stack page. `task_trampoline` jumps to ring 3 for user tasks. `schedule()` updates `esp0` in the TSS. `task_reap` frees the user stack frame. `task_list` shows "ring 0" or "ring 3".
- `include/task.h`: `struct task` got two new fields, `user_entry` and `user_stack`. New `task_create_user`.
- `linker.ld`: the new page-aligned `.user` section with `user_start` and `user_end`, and `EXCLUDE_FILE` on the other sections.
- `Makefile`: the new source files in `SRCS`, and `--no-warn-rwx-segments` in the link flags (see "Older things still work").
- `kernel/kernel.c`: the Milestone 5 demo (letters A and B) was replaced by the Milestone 6 demo: `paging_make_user`, five ring-3 tasks, and one kernel counter task (kept to show both kinds of task share one scheduler). The end message now also prints the free frame count.

## How we know it works

All of these lines come from the real serial log.

```
User programs live at 0x106000 - 0x107000 (open to ring 3).
Multitasking ready: 7 tasks. Free frames: 32409.
Tasks:
  id 0  ring 0  running  turns=1  kernel (idle)
  id 6  ring 3  ready  turns=0  hello
  id 5  ring 3  ready  turns=0  cli
  id 4  ring 3  ready  turns=0  poke
  id 3  ring 3  ready  turns=0  trick
  id 2  ring 3  ready  turns=0  spin
  id 1  ring 0  ready  turns=0  kernel counter
Switching interrupts on. The tasks start now.
Hello from ring 3! I am task 6.
cli program: I will try to switch interrupts off...

[Task 5 'cli' killed: CPU exception 13: General protection fault, at address 0x1061BA]
poke program: I will try to write to the screen at 0xB8000...

[Task 4 'poke' killed: CPU exception 14: Page fault, at address 0x106209, it tried to write to address 0xB8000]
spin program: counting to 30 million without a break...
trick program: I will ask write() to print kernel memory...
trick program: the kernel refused (answer -1). Good kernel.
[Task 3 'trick' exited with code 0]
spin program: done counting.
[Task 2 'spin' exited with code 0]
  task 6: awake again, round 1
[kernel counter 1]
  task 6: awake again, round 2
  task 6: awake again, round 3
[Task 6 'hello' exited with code 0]
Timer: 1 second of uptime (100 ticks)
[kernel counter 2]
[kernel counter 3]

All tasks finished. SinOS is still running.
Heap in use: 48 bytes. Free frames: 32414.
Tasks:
  id 0  ring 0  running  turns=17  kernel (idle)
Type something: Timer: 2 seconds of uptime (200 ticks)
Timer: 3 seconds of uptime (300 ticks)
```

**What each part shows:**

- **`hello` works.** It printed through `write`. It learned its id (6) through `getpid`: the line says "I am task 6", and the task list at the top shows `id 6 ... hello`. `sleep` works: it woke up three times (rounds 1, 2, 3), 300 ms apart, and the other tasks ran in between. It ended with `exit`, and the kernel printed `exited with code 0`.
- **`cli` was killed with exception 13, and `poke` with exception 14.** The `poke` line even names the address it tried to write, `0xB8000`. Both fault addresses (`0x1061BA` and `0x106209`) are **inside the user area** `0x106000` to `0x107000`. That proves the faults really happened in the ring-3 programs, at their own instructions, and not in the kernel. After both kills, **SinOS kept running**: the other tasks went on and the log continues.
- **`trick` got `-1`.** The program says "the kernel refused (answer -1)", and nothing from the kernel's own memory was printed. The pointer check worked.
- **Preemption works on ring-3 programs.** `spin` never makes a system call while it counts, yet the lines of `trick` appear **between** the two `spin` lines. So the timer took the CPU away from `spin` while it was in ring 3, let other tasks run, and later gave it back. That only works if the TSS kernel stack is right. If `esp0` were wrong, the first timer tick in ring 3 would crash the machine.
- **The order of the lines can differ a little between runs.** It depends on which task the timer cuts into, and when. That is normal.
- **The frame count is exact.** Free frames went from **32409** (after the tasks were created) to **32414** at the end. That is **5 more**, exactly the five user stack frames given back by `task_reap`. (The heap keeps the pages it grew into, so those do not come back. That is expected.)
- **The heap holds 48 bytes.** That is task 0's own struct. It now has **11 fields** of 4 bytes each, which is 44 bytes, rounded up to a multiple of 8, which is **48**. In Milestone 5 it was 40: we added two fields, `user_entry` and `user_stack`. So all the other structs and kernel stacks were freed.
- **The ring-0 "kernel counter" task ran next to the ring-3 tasks.** Its three lines are in the log. Ring-0 and ring-3 tasks share the same scheduler.

### Older things still work

All of these were really run:

- **Clean build: 0 warnings.** One thing needs an honest word: the linker would give a warning about a "RWX segment" (a part of memory that is readable, writable and executable at once). We switched that warning off **on purpose** with `--no-warn-rwx-segments` in the Makefile. The `.user` area holds code **and** data together, so it has to be all three. For small test programs that is fine for now.
- **Keyboard after the demo:** the keys `h`, `i`, Shift+`h`, Shift+`1`, Space, `x`, Backspace and Enter gave `hiH! x`, then a backspace character, then a new line.
- **`make DIVZERO_TEST=1 log`** still ends in `CPU exception 0: Divide error (divide by zero)`. **`make PAGEFAULT_TEST=1 log`** still shows the page fault at `0xDEAD0000` "in kernel mode". **`make PANIC_TEST=1 log`** still shows the test panic. So faults in ring 0 still panic as before.
- **The Milestone 4 self-tests** (PMM, paging, heap) still print `OK`.

## Known limitations and what was NOT tested

Limitations (true today, and on purpose for now):

- **All tasks still share ONE address space** (one page directory). Ring-3 programs are protected from touching the **kernel**, but **not from each other**. Every program can read and write the whole `.user` area (including other programs' code and data) and the other tasks' user stacks. Separate address spaces come in Milestone 8.
- **The `.user` pages are writable and executable at the same time.** (That is the RWX warning.)
- **The user stack is one page** (4 KiB) and does not grow.
- **System calls run with interrupts off**, and `write` is capped at 1024 characters per call.
- **`kmalloc` and `kfree` are still not protected against the timer.** This is the limitation carried over from Milestone 5.

Nothing else was tested. In particular, we did **not** test:

- an **unknown system call number** (the code returns `-1`, but we never ran it);
- a **user stack overflow** into the guard page;
- a `write` with a range that is **only partly valid** (for example the start in the user area and the end past it);
- a program that **returns from its function without calling `exit`**. By the code, its `ret` would look for a return address just above the top of its stack page. That is the unmapped guard page, so it should be killed by a page fault. But we never ran it.

## My own words (check-question answers)

Not answered yet. These are the three check questions for Milestone 6. Read the note first, then answer in your own words.

1. **Why can't a ring-3 program just write to `0xB8000` itself?**
   _(Sin to answer)_
2. **Walk through what happens, step by step, when a program calls `write`.**
   _(Sin to answer)_
3. **How does this connect to "privilege escalation" in cybersecurity?**
   _(Sin to answer)_
