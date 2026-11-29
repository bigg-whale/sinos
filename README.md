# SinOS

A hobby 32-bit x86 operating system written from scratch in C and NASM assembly.

### [▶ Play SinOS in your browser](https://bigg-whale.github.io/sinos/)

One click, nothing to install. Or [⬇ download sinos.iso](https://github.com/bigg-whale/sinos/releases/latest/download/sinos.iso) to run it in QEMU or VirtualBox.

[All downloads](https://github.com/bigg-whale/sinos/releases/latest) · [How to open it](#how-to-open-sinos)

<p>
  <img src="screenshots/boot.png" alt="SinOS booting into its shell" width="49%">
  <img src="screenshots/snake.png" alt="Sin Snake, the built-in game" width="49%">
</p>

## What it can do

- Boots through GRUB, **or** through its own two-stage bootloader (no GRUB)
- Text screen driver, serial debug log, keyboard input, timer
- Interrupts and CPU exception handling (a crashing program is killed, the OS keeps running)
- Physical memory manager, paging and a kernel heap (`kmalloc`)
- Multitasking with a scheduler, user mode (ring 3) and system calls
- A RAM disk with files, plus a real hard disk driver (ATA) with a FAT16 file system at `/disk`
- A shell with commands like `ls`, `cat`, `write`, `rm`, `ps`, `mem`, `uptime`, `run`
- Loads and runs separate programs (ELF files) from `/bin`
- Pixel graphics (VGA mode 13h) and **Sin Snake**, a game that saves its high score to disk

## How to open SinOS

SinOS runs inside a **virtual machine**: a program that pretends to be a whole computer, so you can try an OS without touching your real one.

### Option 1: QEMU (recommended)

1. Install QEMU: <https://www.qemu.org/download/> (Windows, macOS and Linux).
2. Download [`sinos.iso`](https://github.com/bigg-whale/sinos/releases/latest/download/sinos.iso).
3. In the folder where you saved it, run:

   ```
   qemu-system-i386 -cdrom sinos.iso -boot d
   ```

**To keep files and your Snake high score**, also download [`sinos-data.img`](https://github.com/bigg-whale/sinos/releases/latest/download/sinos-data.img) (the hard disk) into the same folder and run:

```
qemu-system-i386 -cdrom sinos.iso -boot d -drive file=sinos-data.img,format=raw,if=ide,index=1,media=disk
```

### Option 2: VirtualBox

1. Create a new VM: type **Other**, version **Other/Unknown** (32-bit), 64 MB RAM or more, no hard disk.
2. In **Settings → Storage**, attach `sinos.iso` to the optical drive.
3. Start the VM.

### Using it

When the shell shows `sinos>`, try:

```
help          list every command
ls /          see the files
cat /hello.txt
ps            list running tasks
run hello     start a separate program
game          play Sin Snake (arrows or WASD, P pause, Q quit)
```

## Building from source

Built on Linux (or WSL2 Ubuntu on Windows) with an `i686-elf` cross-compiler.

```
scripts/setup-toolchain.sh   # one-time: cross-compiler, NASM, QEMU, GRUB tools
make                          # build sinos.iso
make run                      # build and boot it in QEMU (GRUB)
make run-own                  # boot with SinOS's own bootloader instead
make shelltest                # automatic test: types commands into the shell
make clean                    # delete everything that was built
```

Run `make check` to see if all the tools are installed. The top of the [`Makefile`](Makefile) lists every target.

## Project layout

| Folder | What's inside |
| --- | --- |
| `boot/` | Multiboot entry point and the own two-stage bootloader |
| `kernel/` | Kernel start, GDT/IDT, interrupts, timer, shell, game |
| `drivers/` | Screen (text and pixels), serial, keyboard, ATA disk |
| `mm/` | Physical memory, paging, heap |
| `proc/` | Tasks, scheduler, user mode, system calls, ELF loader |
| `fs/` | VFS, RAM disk, FAT16 |
| `programs/` | Separate user programs packed into `/bin` |
| `initrd/` | Files that appear on the RAM disk |
| `notes/` | A plain-words write-up for each milestone |
| `docs/` | The play-in-browser page (v86 PC emulator + SinOS disk images) |

## Learn how it works

SinOS was built step by step to learn how an operating system works. [`PLAN.md`](PLAN.md) explains the roadmap, and the [`notes/`](notes) folder has one easy-to-read write-up per milestone, from "Hello from SinOS" to the Snake game.
