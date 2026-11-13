# Milestone 2 — Screen driver + debug output (Nov 13, 2026)

## What we did

SinOS got its first real drivers. The kernel no longer writes into `0xB8000` by hand. It just calls `kprintf("...")`, and the drivers decide where the text goes.

## The big idea: a driver

A driver is code that knows the details of one specific device, so the rest of the kernel doesn't have to.

Real-world picture: a **typewriter**. You don't choose where each letter lands. It remembers its position, moves along after every letter, goes to a new line on Return, and feeds the paper up when the page is full.

## Files added

- `drivers/vga.c`: the screen driver (the typewriter). It remembers a row and column, handles `\n`, wraps at column 80, **scrolls** at the bottom (every row moves up one), and moves the blinking cursor.
- `drivers/serial.c`: the serial port driver (the **black box**). Every message also goes down the serial wire into the Ubuntu terminal.
- `lib/printf.c`: `kprintf()`, our own printf. It fills in blanks: `%d` (normal number), `%x` (hex), `%s` (text), `%c` (one letter).
- `kernel/panic.c`: `panic()`, which shows a white-on-red error screen and stops the CPU for good.
- `lib/string.c`: our own `strlen`, `memcpy`, `memset` and friends.
- `include/io.h`: `outb` / `inb`, for sending and reading bytes on **I/O ports** (numbered lines straight into chips). The cursor and the serial port are both controlled this way.

## New Makefile commands

- `make run`: boots SinOS in a window, and the serial log appears in the terminal.
- `make log`: boots with no window and prints only the serial log.
- `make PANIC_TEST=1 run`: boots a version that deliberately panics.

## How we know it works

- 100 lines printed. The screen ends on lines 79–100, so it scrolled.
- All 100 lines showed up in the serial log, even the ones that scrolled off the screen.
- The panic test showed the red screen, and its colour byte read back as `0x4F`.

## Hex, the hard part (step by step)

1. A **bit** is one switch: off (0) or on (1).
2. Each extra switch doubles the patterns: 1 switch → 2, 2 → 4, 3 → 8, **4 switches → 16 patterns**.
3. Hex has exactly **16 symbols**: 0–9 then A=10, B=11, C=12, D=13, E=14, F=15. 16 patterns, 16 symbols, so **one hex digit = exactly 4 switches**. (Like 16 students and 16 name badges. Normal digits only have 10 badges.)
4. A **byte** is 8 switches = 4 + 4 = **two hex digits**.
5. **My trick:** in a group of 4 switches, the switches are worth **8 4 2 1**. Add up the ones that are on: `1110` = 8 + 4 + 2 = 14 = E.

Example: the screen's colour byte. The left 4 switches are the background, the right 4 are the text colour.

- `0x1E` = `0001 1110` → 1 = blue background, E (14) = yellow text. As a normal number it's 30, which hides both colours.
- `0x4F` = `0100 1111` → 4 = red background, F (15) = white text (the panic screen). As a normal number it's 79, and you can't see a 4 or an F in it.

## My own words (check-question answers)

1. **What does a driver do?** It's code that knows the details of your device.
2. **Why is serial useful when the screen is broken?** You can still read the messages through serial output. They go down a separate wire to the terminal, outside SinOS, so a broken screen can't touch them.
3. **What does `%x` print, and why hex?** It prints hexadecimal. Developers love it because it makes memory readable for us. One hex digit is exactly 4 switches, and 4 + 4 = 1 byte, so a byte is 2 hex digits.

## Mix-up I cleared up

At first I thought "one hex digit fits 4 switches" was because computers group switches in 8. Those are two separate facts. The fit comes from **16 patterns = 16 hex symbols**. The group of 8 (a byte) is why a byte is **two** hex digits.
