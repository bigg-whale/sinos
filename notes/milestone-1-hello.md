# Milestone 1 — "Hello from SinOS" (Nov 13–14, 2026)

## What we did

SinOS boots for the first time. QEMU starts, GRUB shows a menu with "SinOS" for 3 seconds, and then our own code takes over and writes "Hello from SinOS" in yellow on blue.

## The big idea: the screen is memory

In text mode, the memory starting at `0xB8000` is the screen. It is 80 × 25 = 2,000 cells, and each cell is 2 bytes: a letter and its colour.

The graphics card (hardware, not a driver) keeps re-reading that memory about 60 times a second and draws whatever it finds. So we never send anything to the screen. We just write into the memory.

Real-world pictures:
- **Mailboxes:** 2,000 numbered boxes, each with a letter slot and a colour slot. A postman (the graphics card) walks past constantly and paints what's inside.
- **Parking-lot camera:** nobody tells the camera a car arrived. It just keeps watching, so a parked car shows up on screen by itself.

## The boot relay

1. QEMU's firmware starts GRUB.
2. GRUB finds our kernel by its Multiboot header (the magic number `0x1BADB002`), loads it at 1 MiB, and switches the CPU into 32-bit mode.
3. `boot.asm` sets up a 16 KiB stack and calls `kernel_main()`.
4. `kernel.c` clears the screen and writes the message into `0xB8000`.
5. The CPU halts (sleeps forever), and the message stays on screen.

## Files added

- `boot/boot.asm`: the Multiboot header, the stack, then the jump into C.
- `kernel/kernel.c`: clears the screen and writes the message into `0xB8000`.
- `linker.ld`: puts the kernel at 1 MiB, with the Multiboot header first.
- `iso/boot/grub/grub.cfg`: GRUB's menu.
- `Makefile`: `make` builds `sinos.iso`, `make run` boots it in QEMU, `make clean` deletes built files.

## How we know it works

- `make` prints "Multiboot header OK." (GRUB's own checker accepts our kernel).
- A test boot without a window read the memory at `0xB8000` back out: row 12 spells "Hello from SinOS", with colour byte `0x1e` (yellow text, blue background).

## My own words (check-question answers)

1. **Why no `printf`?** There's no OS under us, and no C library either. `printf` would ask an OS to draw the text, and there isn't one.
2. **What's at `0xB8000`?** Each cell holds a letter and its colour. Our code doesn't send anything to the graphics card. The graphics card just keeps looking at what's in `0xB8000` and shows it on screen. Writing into the very first cell puts the letter in the top-left square.
3. **Why a stack before C?** C needs the stack to remember where to return after a function call.

## Mix-up I cleared up

At first I thought our code sends instructions to a graphics driver. It doesn't. There's no driver yet (that's Milestone 2), and nothing is sent. The graphics card hardware reads the memory by itself.
