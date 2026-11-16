# Stretch goal: pixel graphics and a game (Nov 16, 2026)

## What we did

SinOS can now draw **pixels**, not just letters. We added a graphics driver, a tiny drawing library, and a game called **Sin Snake**. Type `game` in the shell to play. When you quit, you're back at the shell and your old text is still on the screen.

This was the last stretch goal. SinOS is finished for now (no 64-bit).

## The big idea: text mode vs pixel mode

Picture two kinds of noticeboard:

| Letter board (text mode) | Pegboard (pixel mode, "mode 13h") |
| --- | --- |
| 80 x 25 slots, each holds one whole letter | 320 x 200 holes, each holds one coloured peg |
| You say "put an A here", the board knows what an A looks like | You place every peg yourself, so a letter is many pegs |
| Memory at `0xB8000`, 2 bytes per slot (letter + colour) | Memory at `0xA0000`, 1 byte per pixel: pixel (x, y) is byte `y * 320 + x` |

In pixel mode a byte is not a colour, it's a **colour number**, like paint-by-numbers. The card's **palette** (the DAC) turns each number into red, green and blue. We set numbers 0-15 to the same 16 colours as text mode, so names like `LIGHT_GREEN` still work.

## How we switch modes without the BIOS

The BIOS has a "change screen mode" helper, but it only works in 16-bit real mode. SinOS runs in 32-bit protected mode, so we can't call it. Instead we do what the BIOS does: we write about 60 settings straight into the VGA card's **registers**: pixels per line, number of lines, how memory is laid out, and so on. It's like a TV settings menu with 60 knobs. `drivers/gfx.c` keeps two full lists of knob values, one for each mode, and sets every knob.

Because this is ordinary kernel code, it works the **same on both boot paths** (GRUB and our own bootloader). Neither bootloader had to change.

## Three things we have to save and put back

When we leave pixel mode, everything has to look exactly as it did before. Three things would be lost:

1. **The font.** The card's memory has 4 "planes". In text mode, plane 2 holds the picture of every letter. Pixel mode uses all 4 planes for pixels, so drawing would wipe out the font. We copy the font out first and copy it back afterwards. Bonus: we use that saved font to draw text in pixel mode too. That's the "built-in font" (8 x 16 pixels per letter).
2. **The text on the screen.** While the game runs, the text driver (`vga.c`) writes into a **hidden copy** instead of the screen (`vga_suspend`). On exit the copy goes back onto the screen (`vga_resume`). Think of a notepad you use while the whiteboard is busy, then copy back onto the board.
3. **The palette.** We save all 256 colours and restore them.

The serial port is never touched, so `kprintf` still reaches the log, and the automatic tests still work.

## The drawing library (`include/gfx.h`)

`gfx_clear`, `gfx_put_pixel`, `gfx_fill_rect`, `gfx_draw_char`, `gfx_draw_text`, and `gfx_present`.

Drawing goes into a hidden **back buffer**, not the screen. Then `gfx_present()` copies the finished picture to the screen in one go. That's **double buffering**. It's like a flip-book artist who draws each page fully before showing it, so you never see a half-drawn frame (flicker).

## The game: Sin Snake (`kernel/game.c`)

- Steer with **arrow keys or WASD**. **P** pauses, **Q or Esc** quits. After game over, **Space** plays again.
- Eat the red square to grow and score. Every 5 points the snake gets faster: a step every 150 ms at first, down to 50 ms.
- **Timing:** the game checks the timer (100 ticks a second) and only moves the snake when the next step is due. In between it naps with `task_sleep(10)`, so the CPU rests.
- **Keys:** the keyboard driver now turns **Esc** into 27, and the **arrow keys** into special codes (0x80-0x83). Arrows send two bytes (`0xE0`, then the key), which we used to throw away. The shell ignores those codes, so they never end up in a command line.
- The game reads the serial port too, so tests can "type" into it.
- **High score:** read from `/disk/snake.hi` when the game starts, and written back when you quit, but only if you beat it. If there is no disk, the best score is simply 0.

## Testing

- `make shelltest` and `make owntest` both pass. They now also run `game` then `q`, and the log shows `game: score 0, best 0` with the shell still working afterwards.
- **New: `make shots` and `make shots-own`** boot SinOS without a window, start the game through the serial port, and save 4 screenshots in `build/shots/` (shell, game, snake after a turn, shell again). They use QEMU's "monitor" (its control console) to take pictures, and `scripts/ppm2png.py` converts them to PNG. Checked by eye on both boot paths: the game draws correctly, the snake turns, and the text screen and font come back perfectly.
- A hand test showed the game reads a saved high score (`best 7`).
- A bug found by the screenshots and fixed: the first round started with the snake going **up** instead of right, because the direction was read before the new round set it.

- **Played by hand (Nov 17, 2026)** in a QEMU window with a real keyboard: three rounds, scores 0, 3 and 4. So eating, growing and crashing work, and the new best (4) was **written** to `/disk/snake.hi` (checked from outside with `mtype`).

**Not tested:**
- Speeding up (needs 5+ points), pause, and restarting with Space were not checked one by one.
- Which keys were used by hand is not recorded, so arrows vs WASD is not confirmed separately.
- Real hardware (only QEMU).

## Check questions

1. In pixel mode, why is a pixel's byte a colour **number** and not a colour? What turns the number into a real colour?
2. Why can't SinOS just ask the BIOS to change the screen mode, and what does it do instead?
3. Why do we save the font before switching to pixel mode, and what would you see back at the shell if we forgot?
