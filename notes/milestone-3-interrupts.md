# Milestone 3: Interrupts, timer and keyboard (Nov 14, 2026)

## What we did

SinOS can now react to the outside world. A key press, a tick of the clock and a CPU error all make the CPU stop, run our code, and carry on. You can type on the screen, an uptime counter ticks in the corner, and a divide by zero shows an error screen instead of rebooting.

## The big idea: interrupts

An interrupt is a tap on the CPU's shoulder: "something needs you now".

Real-world picture: **cooking when the phone rings**. You put the spoon down, answer the call, then pick the spoon up again exactly where you left it. You don't stand by the phone checking it every 5 seconds. That checking is called **polling**, and it wastes all your time. An interrupt lets you cook until the phone actually rings.

## The five steps

### Step 1: the GDT

The **GDT** (Global Descriptor Table) is the **security desk's list of badge types**. The CPU requires one.

Ours has 3 lines:

1. **Null**: an empty line. The CPU insists the first one is empty.
2. **Kernel code** (selector `0x08`): the badge for running code.
3. **Kernel data** (selector `0x10`): the badge for reading and writing data.

GRUB had lent us its own table. We replaced it with ours. You can see it in the log: the **CS** register (which badge the running code carries) changed from `0x10` to `0x8`.

### Step 2: the IDT

The **IDT** (Interrupt Descriptor Table) is the **emergency contact sheet on the wall**. Each line says: "if interrupt N happens, run this function".

- Interrupts **0 to 31** are **CPU exceptions**: errors the CPU itself notices, like divide by zero (0) or page fault (14).
- The small functions in `isr.asm` are called **stubs**. Each stub saves all the registers, calls our C function, restores the registers, and then runs `iret` (return from interrupt). Saving and restoring is the "remember where the spoon was" part.

**Triple fault.** Imagine the contact sheet is blank, and the backup sheet is blank too. Now something goes wrong and nobody knows who to call, so everyone runs out of the building. For the CPU that goes in three stages:

1. A **fault** happens, and there is no handler for it.
2. The CPU tries the **double fault** handler (interrupt 8), and there is none of those either.
3. **Triple fault**: the CPU gives up and **resets itself**. QEMU shows that as the machine rebooting.

That is why a missing IDT looks like "it just reboots forever".

### Step 3: the PIC

The **PIC** (Programmable Interrupt Controller) is a **receptionist with 16 phone lines** (the **IRQs**) and **one boss** (the CPU). The timer, the keyboard and the other devices each have a line.

- **Mask** = "do not put this line through". At the start we mask all 16, then unmask one when its driver is ready.
- **EOI** (End Of Interrupt) = "I'm done, next call please". If we forget it, the receptionist waits forever and no more calls from that line come through.

**Remap.** By default the PIC numbers the timer as interrupt **8**. But interrupt 8 is also the **double fault**. The CPU could not tell "timer ticked" from "something is badly broken". So we moved the IRQs to **32 to 47**, out of the way of the CPU's 0 to 31.

### Step 4: the timer (PIT)

The **PIT** (Programmable Interval Timer) is a **metronome**.

- Its crystal pulses **1,193,182 times a second**.
- That is far too fast for us, so we divide by **11,931**.
- 1,193,182 / 11,931 is about **100 ticks a second**.
- One tick = **10 ms**.
- **Uptime = ticks / 100**.

Each tick is IRQ 0, which arrives as interrupt 32. The tick is the heartbeat the kernel will use later to switch between programs.

### Step 5: the keyboard

The keyboard sends **scancodes**. A scancode is the number of a **key**, not a letter. The keyboard doesn't know about layouts, Shift or languages. It only says "key number 30 went down". Our driver decides that means `a` or `A`.

- Every key sends a **press code** when it goes down and a **release code** when it comes up (the same number with the top bit switched on). That is how we know when Shift is being **held**.
- The driver **tracks Shift and Caps Lock** itself. Shift is down between its press and its release. Caps Lock flips on each press. Caps Lock only changes letters, and Shift plus Caps Lock gives lowercase again.
- Two lookup tables turn a scancode into a character: one normal, one shifted.
- It is all interrupt driven. No code sits and checks the keyboard. The keyboard rings (IRQ 1) only when something happened.
- The screen driver now handles Backspace: it steps back and blanks the cell.

## Files added

- `kernel/gdt.c` and `include/gdt.h`: the GDT (the badge list).
- `kernel/idt.c` and `include/idt.h`: the IDT (the contact sheet) and the C handlers for exceptions and IRQs.
- `kernel/isr.asm`: the stubs that save registers, call C, restore, and `iret`.
- `kernel/pic.c` and `include/pic.h`: the receptionist (remap, mask, unmask, EOI).
- `kernel/timer.c` and `include/timer.h`: the metronome, plus the uptime in the top-right corner.
- `drivers/keyboard.c` and `include/keyboard.h`: the keyboard driver.
- `drivers/vga.c` changed: Backspace now erases.

## New Makefile commands

- `make DIVZERO_TEST=1 run`: boots a version that divides by zero on purpose, to show the exception screen.

## How we know it works

- CS before `gdt_init` was `0x10` (GRUB's table). After, it was `0x8` (our table).
- The divide-by-zero test showed `CPU exception 0: Divide error` at address `0x1000CF`. That address is the `idiv` instruction, and `eax` was `0x2A`, which is 42, the number we tried to divide.
- During step 3, before the timer driver existed, the log showed `Interrupt 32 arrived: IRQ 0 (no handler yet)`. So the timer arrived as 32, not 8, and the remap worked. (That line no longer prints, because the timer driver now handles IRQ 0.)
- The log showed `Timer: 1 second of uptime (100 ticks)`, so the timer really runs at 100 ticks a second.
- Keyboard test: we sent the keys `h`, `i`, Shift+`h`, Shift+`1`, Caps Lock, `a`, Shift+`a`, Caps Lock, Space, `x`, Backspace and Enter. The serial log got `hiH!Aa x`, then a backspace character, then a new line. So Shift, Caps Lock, Shift plus Caps Lock, Backspace and Enter all work.

## Lesson from a mistake

The first divide-by-zero test did **not** fire. The compiler was clever enough to work out `1 / zero` without really dividing, so the CPU never saw a divide at all.

The fix was to hide both numbers with `volatile`. That tells the compiler "these can change behind your back, so don't guess". Now it has to make the CPU really divide, and the exception fires.

## My own words (check-question answers)

Not answered yet. On Nov 14, 2026 I decided to build the rest of SinOS first and come back to learn and answer these later.

1. **What's the difference between polling and interrupts?**
   _(Sin to answer)_
2. **Why do we remap the PIC?**
   _(Sin to answer)_
3. **What is a scancode, and why doesn't the keyboard just send `'a'`?**
   _(Sin to answer)_
4. **What's a triple fault, and why does it make QEMU reboot?**
   _(Sin to answer)_
