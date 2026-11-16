# SinOS — Project Plan & Learning Guide

Nov 12, 2026 · @Kushagra

## 1. What an operating system is

An operating system (OS) is the first real program your computer runs, and its job is to manage the hardware so every other program doesn't have to. Windows, Linux, macOS and Android are all operating systems.

**Real-world picture: a restaurant.** The hardware is the kitchen: the stove is the CPU, the counter space is RAM, the storeroom is the SSD. Apps are customers. The OS is the manager: it decides who gets cooked for next, gives each table its own space, and stops one customer from eating off another's plate.

### The 7 jobs of an OS

1. **Start the machine and take control of the hardware** (booting).
2. **Share the CPU** between many programs so they seem to run at once (scheduling).
3. **Hand out RAM** and keep each program's memory private (memory management).
4. **Talk to devices** like the keyboard, screen and disk (drivers).
5. **Organise data into files and folders** (file system).
6. **Protect itself and programs from each other** (privilege levels, memory protection).
7. **Give programs and people a way in**: system calls for programs, a shell or desktop for you.

### Kernel vs everything else

The **kernel** is the core of the OS: the part that does the 7 jobs. Windows also ships File Explorer, Settings and the taskbar, but those are just programs sitting on top of the kernel. SinOS will be a kernel plus a small text shell.

### Kernel mode vs user mode

The CPU itself has privilege levels, called rings. The kernel runs in **ring 0** (can do anything) and apps run in **ring 3** (restricted).

**Real example:** when you press Save in Notepad, Notepad is not allowed to touch your SSD. It asks the Windows kernel through a **system call**, and the kernel's SSD driver does the actual writing. That one rule is why a crashing app doesn't take down the whole laptop.

&#91;embedded content: the three layers of a computer · and which milestone builds each kernel part\]

Every request flows down through the kernel and every hardware event flows back up through it. SinOS is the middle layer.

## 2. Why we're building SinOS

We're building it because almost every CS basic you said you're weak on lives inside an OS, and building one turns them from theory into things you watched run.

| What you'll finally understand | Where you meet it in SinOS |
| --- | --- |
| What happens when you press the power button | Milestone 1: booting |
| How text gets onto a screen | Milestone 1–2: screen driver |
| How a key press reaches a program | Milestone 3: interrupts + keyboard |
| What RAM really does, and why apps can't read each other's memory | Milestone 4: memory + paging |
| How 50 apps run "at once" on a few CPU cores | Milestone 5: multitasking |
| Why an app can't crash the whole laptop | Milestone 6: user mode + system calls |
| What a file and a folder actually are | Milestone 7: file system |
| What happens when you double-click an .exe | Milestone 8: program loader |

### Why it matters for you

- **College:** Operating Systems is a core BTech CSE subject. You'll walk in having already built scheduling, paging and processes.
- **Cyber:** buffer overflows, privilege escalation and kernel exploits only make sense once you know how memory and privilege levels work. This is that layer.
- **Coding in general:** you'll read a lot of C, and C is under Java, Python, game engines and Windows itself.

### What SinOS will be at the end

- Boots in QEMU (a virtual PC on your laptop) through the GRUB bootloader.
- Has its own screen and keyboard drivers, written by us.
- Manages memory itself, with paging.
- Runs several tasks at the same time.
- Has a small file system with a few files in it.
- Has a shell with commands like `help`, `ls`, `cat`, `ps`, `mem`, `clear` and `run`.
- Can load and run a separately compiled program.

### What SinOS will NOT be

No mouse, no graphics desktop, no internet, no USB, no running Windows apps, and it won't run on your real laptop hardware. Every hobby OS starts like this, and that's fine: the concepts are identical to Windows, just at a smaller scale.

### Why 32-bit x86

We target 32-bit x86 (the "i386" family), not 64-bit. It's simpler, it's the best documented for hobby OS work, and GRUB can load it directly. Every concept carries over to 64-bit, which you could try later.

## 3. How a computer boots

Booting is a relay race: each stage is a small program whose only job is to load the next, bigger one, until the kernel is in control.

1. **Power on.** The power supply stabilises and the CPU resets. A reset CPU always starts running code at one fixed address, which points into a chip on the motherboard.
2. **Firmware runs.** That chip holds the firmware: BIOS on old PCs, UEFI on modern ones like your LOQ. It checks the RAM and devices (the POST) and looks for something bootable.
3. **Bootloader is loaded.** Old BIOS reads the first 512 bytes of the disk (the boot sector, which must end in the bytes `0x55 0xAA`). UEFI instead loads a `.efi` file from a special partition. On your laptop, this is Windows Boot Manager.
4. **Bootloader loads the kernel.** We use **GRUB**, the same bootloader most Linux systems use. It finds our kernel file, copies it into RAM at 1 MiB, switches the CPU into 32-bit mode, and hands over a map of the machine's memory.
5. **Our assembly entry point runs.** `boot.asm` sets up a stack (C can't run without one) and calls `kernel_main()`.
6. **Our C kernel takes over.** It sets up the CPU tables, drivers, memory and tasks, then starts the shell. From here, everything that happens is code we wrote.

### Real mode vs protected mode

Every x86 CPU, even your Ryzen, wakes up pretending to be a 1978 Intel 8086: 16-bit, 1 MB of memory, no protection. That's **real mode**. GRUB switches it to **32-bit protected mode**, which unlocks 4 GB of address space, privilege rings and paging. (64-bit "long mode" is a further step we skip.)

### Where QEMU fits

QEMU pretends to be the whole PC: motherboard, CPU, RAM, screen, keyboard and firmware. We pack GRUB and our kernel into a bootable `.iso` file, and QEMU boots it exactly like a real PC would boot a USB stick. Nothing touches your real disk.

## 4. Every tool, explained

We need about nine tools. The mentor installs and runs all of them for you, but you should know what each one does.

| Tool | What it is | Why we need it |
| --- | --- | --- |
| **WSL2** | Ubuntu Linux running like an app inside Windows | OS-dev tools are built for Linux. Your Windows stays exactly as it is. |
| **Cross-compiler** (`i686-elf-gcc`) | A C compiler that targets a bare x86 machine with no OS | Normal gcc assumes Windows or Linux exists underneath and quietly adds their code. Ours must assume nothing. |
| **NASM** | An assembler: turns assembly language into machine code | Some jobs C can't do, like setting up the stack or the first lines that handle an interrupt. |
| **Linker** (`ld` + `linker.ld`) | Stitches all compiled pieces into one kernel file | Our linker script also decides *where in memory* the kernel lives (from 1 MiB up). |
| **GRUB** (`grub-mkrescue`, `xorriso`) | The bootloader, plus a tool that builds a bootable `.iso` | Saves us writing a bootloader, so we spend time on the kernel itself. |
| **QEMU** (`qemu-system-i386`) | Software that pretends to be a whole PC | Boots SinOS in a window. Crashes there can't hurt your laptop. |
| **GDB** | A debugger that can pause QEMU's virtual CPU | When SinOS freezes, we stop the CPU and look at exactly which instruction it was on. |
| **Make** | Runs a recipe of build commands | One command, `make run`, rebuilds everything and launches QEMU. |
| **Git** | Save points for code | After each milestone we commit. If something breaks boot, we jump back. |

### Why a *cross*-compiler (this confuses everyone)

When you compile `printf("hi")` on Windows, the compiler links in Windows' C library, and at runtime Windows does the real work. In SinOS there is no Windows, no Linux and no C library underneath, so there's no `printf`, no `malloc` and no files until we write them. The cross-compiler produces "freestanding" code that assumes nothing exists.

Building it from source takes roughly 20–40 minutes of compiling, once. If that fails, the mentor can fall back to Ubuntu's normal gcc with special flags (`-m32 -ffreestanding -nostdlib`).

### One-time setup checklist

- [ ] Turn on virtualisation in the laptop's BIOS if it's off (AMD calls it **SVM**). Windows Task Manager → Performance → CPU shows "Virtualization: Enabled".
- [ ] Install WSL2 with Ubuntu (may need one restart).
- [ ] Install `build-essential`, `nasm`, `qemu-system-x86`, `grub-pc-bin`, `grub-common`, `xorriso`, `gdb`, `git`.
- [ ] Build or install the `i686-elf` cross-compiler.
- [ ] Create the `sinos` project and a Git repo.
- [ ] Test: QEMU opens a window from inside WSL.

## 5. Project folder structure

The project is split by OS job, so each folder maps to one milestone. Files appear gradually; this is the shape at the end.

```
sinos/
├── Makefile            build recipe: `make` builds, `make run` boots QEMU
├── linker.ld           tells the linker where in memory each part goes
├── iso/boot/grub/
│   └── grub.cfg        GRUB's menu: "boot SinOS"
├── boot/
│   └── boot.asm        Multiboot header + first instructions, sets up the stack
├── kernel/
│   ├── kernel.c        kernel_main(): starts everything in the right order
│   ├── gdt.c           memory segments + privilege levels table
│   ├── idt.c           interrupt table: "if X happens, run this function"
│   ├── isr.asm         low-level interrupt entry stubs
│   ├── pic.c           sets up the interrupt controller chip
│   ├── timer.c         the clock that ticks 100 times a second
│   └── panic.c         the "blue screen" when something goes badly wrong
├── drivers/
│   ├── vga.c           text on screen
│   ├── keyboard.c      key presses → characters
│   └── serial.c        sends logs to your terminal for debugging
├── mm/                 memory management
│   ├── pmm.c           physical memory: which 4 KiB chunks of RAM are free
│   ├── paging.c        virtual → physical address mapping
│   └── heap.c          kmalloc() / kfree(), our own malloc
├── proc/               processes
│   ├── task.c          creating tasks + the scheduler
│   ├── switch.asm      the context switch (save one task, load another)
│   └── syscall.c       system calls: how programs ask the kernel for things
├── fs/
│   ├── vfs.c           open/read/close, the same for every file system
│   └── ramfs.c         a simple file system that lives in RAM
├── shell/
│   └── shell.c         reads commands, runs them
├── user/
│   └── hello.c         a separate program SinOS loads and runs
├── lib/
│   ├── string.c        memcpy, strlen, strcmp: we write our own
│   └── printf.c        our own kprintf()
├── include/            .h header files for all of the above
└── notes/              your notes, one file per milestone
```

**Why `lib/` exists:** there is no C standard library in SinOS. Even `strlen` and `memcpy` have to be written by us, which is a good lesson on its own: those "built-in" functions are just normal code someone wrote.

## 6. The roadmap, milestone by milestone

Nine milestones, each building on the last: you can't have multitasking without interrupts, or a shell without a keyboard. Every milestone has a concept, a real-world picture, what we build, how we know it's done, and the questions you must answer before we move on.

### Milestone 0 — Setup

**What we build:** the toolchain from section 4, an empty project, and a Git repo.

**Done when:** `make` runs without errors and QEMU opens a window from WSL.

### Milestone 1 — "Hello from SinOS"

**Concept: memory-mapped screen.** In text mode, the screen *is* a piece of memory starting at address `0xB8000`. It holds 80 × 25 characters, each stored as 2 bytes: the letter and its colour. Write `'H'` into that memory and an H appears.

**Real-world picture:** a whiteboard with a camera pointed at it, always live on a TV. You never "send" anything to the TV; you just write on the board.

**What we build:** `boot.asm` with the Multiboot header GRUB looks for, a stack, `kernel_main()`, and a loop that writes our message into `0xB8000`.

**Done when:** QEMU boots through GRUB and shows "Hello from SinOS" in colour.

**Check questions:**

1. Why can't we just call `printf` here?
2. What lives at `0xB8000`, and why does writing there show text?
3. Why does `boot.asm` have to set up a stack before C code runs?

**Optional side quest:** a 512-byte boot sector in pure assembly that prints one letter using the BIOS. It's the most "from scratch" thing possible and takes an evening.

### Milestone 2 — A real screen driver + debug output

**Concept: drivers.** A driver is the code that knows how to talk to one specific device. Ours will handle scrolling, new lines, colours and a blinking cursor. We also add a **serial port** driver, so logs appear in your terminal even when the screen breaks.

**Real-world picture:** the driver is a translator who speaks "screen hardware". The rest of the kernel says "print this", and the translator handles the details.

**What we build:** `vga.c`, `serial.c`, our own `kprintf()` (with `%d`, `%x`, `%s`), and `panic()` for fatal errors.

**Done when:** printing 100 lines scrolls the screen, and logs show in the terminal too.

**Check questions:**

1. What does a driver do, in one sentence?
2. Why is serial output useful when the screen is broken?
3. What does `%x` print, and why do OS developers use hex everywhere?

### Milestone 3 — Interrupts, timer and keyboard

**Concept: interrupts.** An interrupt is hardware tapping the CPU on the shoulder: "a key was pressed", "10 ms passed". The CPU pauses what it's doing, runs a handler, then resumes. The **IDT** (interrupt descriptor table) is the list saying which function handles which interrupt. Errors are interrupts too: divide by zero is number 0, page fault is 14.

**Real-world picture:** a doorbell. Without one, you'd walk to the door every second to check (that's called **polling**). With one, you get on with life and react only when it rings.

**What we build:**

- **GDT:** a table the CPU requires that describes memory segments and privilege levels.
- **IDT + `isr.asm`:** handlers for all 32 CPU exceptions, each printing a clear error instead of a silent reboot.
- **PIC remap:** the interrupt controller chip by default numbers hardware interrupts 0–15, clashing with CPU exceptions 0–31, so we move them to 32–47.
- **Timer (PIT):** ticks 100 times a second, giving us uptime and, later, the heartbeat for multitasking.
- **Keyboard driver:** the keyboard sends **scancodes** (key numbers, not letters), and we translate them, including Shift and Caps Lock.

**Done when:** you can type on SinOS's screen, an uptime counter ticks, and a deliberate divide-by-zero shows an error screen instead of rebooting.

**Check questions:**

1. What's the difference between polling and interrupts?
2. Why do we remap the PIC?
3. What is a scancode, and why doesn't the keyboard just send `'a'`?
4. What's a **triple fault**, and why does it make QEMU reboot?

### Milestone 4 — Memory management and paging

**Concept: physical vs virtual memory.** Physical memory is the real RAM. With **paging** on, every address a program uses is *virtual*, and the CPU translates it to a physical address through **page tables** the kernel controls. Memory is handled in 4 KiB chunks: **pages** (virtual) and **frames** (physical).

**Real-world picture:** a hotel keycard. Your card says "room 5", and the front desk decides which real room that is. Two guests can both have "room 5" on their cards and still sleep in different rooms. That's why program A can't read program B's memory: its addresses simply lead somewhere else.

**What we build:**

- **Physical memory manager:** reads GRUB's memory map and tracks which frames are free, using a bitmap (one bit per 4 KiB frame).
- **Paging:** a page directory and page tables, then switching paging on (registers `CR3` and `CR0`).
- **Page fault handler:** prints the exact address that was accessed (from register `CR2`).
- **Heap:** `kmalloc()` and `kfree()`, our own `malloc`.

**Done when:** `kmalloc` hands out and reuses memory correctly, and touching an unmapped address prints a page fault with that address instead of crashing.

**Check questions:**

1. What's the difference between a virtual and a physical address?
2. Using the hotel picture, why can't two programs read each other's memory?
3. Is a page fault always a bug? (Hint: Windows' pagefile.)
4. What does `kmalloc` have to track to make `kfree` work?

### Milestone 5 — Multitasking

**Concept: the context switch.** A CPU core runs one thing at a time. Multitasking is an illusion: every timer tick (10 ms), the kernel saves the current task's registers and stack, loads another task's, and continues it. Doing that 100 times a second looks like everything runs at once.

**Real-world picture:** a chess master playing 20 boards. She makes one move, remembers the position, walks to the next board. Each opponent feels like they have her attention.

**What we build:**

- A **task** structure: ID, saved registers, its own stack, state (running, ready, sleeping).
- `switch.asm`: the context switch itself, about 20 lines of assembly.
- A **round-robin scheduler**: each ready task gets a turn in order.
- **Preemption:** the timer interrupt forces the switch, so one task can't hog the CPU.

**Done when:** two tasks print `A` and `B` interleaved on screen, and a third counts up, all "at the same time".

**Check questions:**

1. What exactly gets saved during a context switch, and why?
2. Preemptive vs cooperative multitasking: what's the difference?
3. What would happen if we switched tasks a million times a second?

### Milestone 6 — User mode and system calls

**Concept: protection.** Until now everything runs in ring 0, so any bug can wreck the kernel. Now programs run in ring 3. They can't touch hardware or kernel memory. To do anything, they make a **system call**: a deliberate interrupt (`int 0x80`) asking the kernel for help.

**Real-world picture:** a bank. Customers (ring 3) can't walk into the vault. They go to the counter (system call), and the teller (kernel) checks the request and does it for them.

**What we build:** the switch into ring 3, the **TSS** (tells the CPU which kernel stack to use when a ring-3 program gets interrupted), and system calls like `write`, `exit`, `sleep` and `getpid`.

**Done when:** a ring-3 program prints through a system call, and a ring-3 program that tries a forbidden instruction gets killed while SinOS keeps running.

**Check questions:**

1. Why can't a ring-3 program just write to `0xB8000` itself?
2. Walk through what happens, step by step, when a program calls `write`.
3. How does this connect to "privilege escalation" in cybersecurity?

### Milestone 7 — File system

**Concept: files are just bytes plus bookkeeping.** A file is a name, a size and some bytes stored somewhere. A folder is a special file that lists names and where to find them. A **VFS** (virtual file system) gives every program the same `open`, `read`, `close`, whatever the storage underneath.

**Real-world picture:** a library. Books (files) sit on shelves (storage), and the catalogue (directory) tells you which shelf. You never search shelf by shelf.

**What we build:** a VFS layer and a RAM-based file system. GRUB loads a bundle of files into memory at boot (an "initrd"), and SinOS reads it like a disk.

**Done when:** SinOS lists its files and prints the contents of `readme.txt`.

**Check questions:**

1. What does a directory actually contain?
2. Why bother with a VFS layer instead of reading the RAM disk directly?
3. What would we need to add to save files that survive a reboot?

### Milestone 8 — Shell and program loader

**Concept: loading a program.** A program file isn't just code; it has a header saying which parts go where in memory and where execution starts. Windows' `.exe` uses a format called **PE**, and Linux uses **ELF**. We'll use ELF. Loading means: read the header, create a fresh address space, copy each part in, create a task, jump to the start address in ring 3.

**Real-world picture:** a flat-pack furniture kit. The instruction sheet (header) says which pieces go where, and the loader assembles it before you sit on it.

**What we build:**

- **The shell:** reads a line, splits it into words, runs the matching command. Commands: `help`, `clear`, `echo`, `ls`, `cat`, `ps`, `mem`, `uptime`, `run`.
- **The ELF loader:** `run hello` loads `hello.c`, compiled separately, from the file system and runs it as its own process.

**Done when:** you boot SinOS, type `run hello`, and a separate program prints "Hello from userland" and exits cleanly back to the shell.

**Check questions:**

1. What happens, step by step, when you double-click an `.exe` on Windows?
2. Why does each program get its own address space?
3. What's the difference between a program and a process?

### Stretch goals (only if time is left)

- ~~Write our own bootloader instead of GRUB.~~ **Done** (Nov 16, 2026; `notes/stretch-bootloader.md`).
- ~~A real disk driver (ATA) and the FAT file system, so files survive reboots.~~ **Done** (Nov 16, 2026; `notes/stretch-disk-and-fat.md`).
- ~~Pixel graphics mode, then a tiny game running *inside* SinOS.~~ **Done** (Nov 16, 2026; `notes/stretch-graphics-and-game.md`).
- Move to 64-bit. **Not planned.** SinOS is finished for now (decided by Sin, Nov 16, 2026).

## 7. Two-week timeline

The plan fits all nine milestones into Nov 13–24 at 2 to 3 hours a day, leaving a week of buffer before December exams begin.

&#91;embedded content: SinOS plan · 9 milestones, Nov 13–26\]

These dates are a plan, not a promise. Java exams come first, so nothing is planned after Dec 1. The hardest milestones (3 to 6) are packed into the first week. If we slip past the buffer, Milestone 6 is cut first.

## 8. How we work

The mentor writes the code. Sin's job is to understand every piece well enough to explain it.

### The loop for every milestone

1. **Explain:** The mentor explains the concept in plain words with a real-world example, before any code.
2. **Build:** The mentor writes the code, explaining each file in a few lines as it goes.
3. **Run:** `make run`. You watch it boot and tell the mentor what you see.
4. **Read:** you open the 2–3 most important files and the mentor walks you through them line by line.
5. **Quiz:** you answer that milestone's check questions. Can't answer one? The mentor re-explains, then asks again.
6. **Notes:** you write (or dictate) a short note in `notes/` in your own words.
7. **Save:** Git commit, so we can always come back to a working version.

**The one rule:** if you can't explain a milestone in 3 sentences, we don't move on.

## 9. What can go wrong

OS bugs rarely show an error message: they look like a freeze or a reboot loop. Here's what to expect and the plan for each.

| Problem | What you'll see | What we do |
| --- | --- | --- |
| Triple fault | QEMU reboots over and over, or flashes and closes | Run QEMU with `-no-reboot -d int` to log the last interrupts, then fix the handler that failed |
| Freeze | Screen stops, nothing responds | Attach GDB, pause the CPU, see which instruction it's stuck on |
| Memory corruption | Random weird behaviour that changes between runs | Serial logs, guard checks in `kmalloc`, and stepping through with GDB |
| Cross-compiler won't build | Errors during Milestone 0 | Fall back to Ubuntu's gcc with `-m32 -ffreestanding -nostdlib` |
| WSL2 won't install | Error about virtualisation | Turn on AMD SVM in the laptop's BIOS |
| Falling behind | Day 10 and still on Milestone 5 | Cut Milestone 6, keep the file system and shell. A working smaller OS beats a broken bigger one. |
| Exams | Java needs the time | Java comes first. SinOS waits; Git keeps everything safe. |

## 10. Glossary

Every term in this doc, in the order you'll meet it.

| Term | Plain meaning |
| --- | --- |
| Bit / byte | A bit is a 0 or 1. A byte is 8 bits, enough for one letter. |
| Hex | Base-16 numbers (0–9, A–F), written `0x…`. One hex digit = 4 bits, so it maps neatly onto memory. |
| Register | A tiny, super-fast storage slot inside the CPU, like `EAX` or `ESP`. |
| Stack | Memory where functions keep local variables and return addresses, last-in first-out. |
| Firmware (BIOS / UEFI) | Code on a motherboard chip that runs first and finds something to boot. |
| Bootloader | Small program that loads the kernel into memory (we use GRUB). |
| Multiboot | The standard that lets GRUB recognise and load our kernel. |
| Kernel | The core of the OS, running with full control of the hardware. |
| Real mode / protected mode | The CPU's old 16-bit mode vs its 32-bit mode with protection and paging. |
| Ring 0 / ring 3 | CPU privilege levels: kernel (anything allowed) vs apps (restricted). |
| Freestanding | Code that assumes no OS or C library exists. |
| Linker script | Instructions telling the linker where in memory each part of the kernel goes. |
| Memory-mapped I/O | Controlling a device by writing to special memory addresses, like `0xB8000` for the screen. |
| Port I/O (`inb` / `outb`) | Talking to a device through numbered CPU "ports" instead of memory. |
| Driver | Code that knows how to operate one specific device. |
| GDT | CPU table describing memory segments and their privilege levels. |
| Interrupt | A signal that makes the CPU pause and run a handler. |
| IRQ | A hardware interrupt line, like IRQ0 (timer) or IRQ1 (keyboard). |
| Exception | An interrupt caused by an error, like divide-by-zero or a page fault. |
| IDT | Table mapping each interrupt number to its handler function. |
| PIC | The chip that collects hardware interrupts and forwards them to the CPU. |
| PIT | The timer chip that fires interrupts at a fixed rate. |
| Polling | Repeatedly checking a device instead of waiting for an interrupt. |
| Scancode | The number a keyboard sends for a key; we translate it into a letter. |
| Triple fault | An error while handling an error while handling an error: the CPU gives up and resets. |
| Physical address | A real location in RAM. |
| Virtual address | The address a program uses; the CPU translates it to a physical one. |
| Paging | The system that does that translation, in 4 KiB pieces. |
| Page / frame | A 4 KiB piece of virtual memory / of physical RAM. |
| Page table / page directory | The kernel's lookup tables for virtual → physical translation. |
| Page fault | The CPU couldn't translate an address; the kernel decides what to do. |
| Heap | Memory handed out on request (`kmalloc`) and returned later (`kfree`). |
| Task / process | A running program with its own registers, stack and (later) address space. |
| Context switch | Saving one task's state and loading another's. |
| Scheduler | The code that decides which task runs next. |
| Preemptive | The kernel can take the CPU away from a task (via the timer). |
| System call | A program's request to the kernel, like "write this text". |
| TSS | A CPU structure saying which kernel stack to use when ring 3 is interrupted. |
| File system | The rules for storing files and folders on a disk or in memory. |
| VFS | A layer that gives every file system the same `open` / `read` / `close`. |
| initrd | A bundle of files GRUB loads into RAM at boot, used as SinOS's disk. |
| ELF / PE | Program file formats: ELF on Linux (and SinOS), PE for Windows `.exe`. |
| Shell | The program that reads your commands and runs them. |
| QEMU | Software that emulates a whole PC. |
| GDB | Debugger that can pause and inspect a program, or QEMU's whole virtual CPU. |
