/*
 * vga.c: the screen driver (the "typewriter").
 *
 * The screen is still the memory at 0xB8000 from Milestone 1: 80 x 25
 * cells of 2 bytes (character + colour). What's new is that the driver
 * keeps track of a position, so nobody else has to:
 *
 *   - each character goes at the current position, then the position moves on
 *   - '\n' jumps to the start of the next row
 *   - at column 80 we wrap to the next row
 *   - below row 25 we scroll: every row moves up one, the bottom row is blanked
 *   - after each change we tell the graphics card where to draw the cursor
 */

#include "vga.h"
#include "io.h"
#include <stddef.h>

#define VGA_WIDTH  80
#define VGA_HEIGHT 25
#define VGA_MEMORY ((volatile uint16_t *)0xB8000)

/* Where the driver writes. Normally the real screen. While the card is in
 * pixel graphics mode (see gfx.c) the text screen does not exist, so the
 * driver writes into a hidden copy instead, and copies it back afterwards.
 * Like writing on a notepad while the whiteboard is being used for a
 * drawing, then copying the notes back onto the board. */
static volatile uint16_t *screen = VGA_MEMORY;
static uint16_t hidden_copy[80 * 25];

/* The graphics card's control ports. To change one of its settings we
 * first write the setting's number to the INDEX port, then the new value
 * to the DATA port. Like dialling an extension, then talking. */
#define VGA_INDEX 0x3D4
#define VGA_DATA  0x3D5
#define REG_CURSOR_START 0x0A /* top scanline of the cursor block */
#define REG_CURSOR_END   0x0B /* bottom scanline of the cursor block */
#define REG_CURSOR_HIGH  0x0E /* cursor position, high byte */
#define REG_CURSOR_LOW   0x0F /* cursor position, low byte */

/* The driver's memory: where we are, and what colour we write in. */
static size_t  row;
static size_t  column;
static uint8_t current_colour;

static uint16_t cell(char c, uint8_t col)
{
    return (uint16_t)(uint8_t)c | (uint16_t)col << 8;
}

/* Tell the graphics card which cell the blinking cursor sits on. The
 * position is one number (row * 80 + column), sent as two bytes. */
static void move_cursor(void)
{
    if (screen != VGA_MEMORY)        /* in graphics mode: there is no cursor */
        return;
    uint16_t pos = (uint16_t)(row * VGA_WIDTH + column);
    outb(VGA_INDEX, REG_CURSOR_HIGH);
    outb(VGA_DATA, (uint8_t)(pos >> 8));
    outb(VGA_INDEX, REG_CURSOR_LOW);
    outb(VGA_DATA, (uint8_t)(pos & 0xFF));
}

/* Make the cursor a thin underline (scanlines 14-15 of each 16-line cell).
 * Bit 5 of REG_CURSOR_START is "cursor off", so leaving it 0 turns it on. */
static void enable_cursor(void)
{
    outb(VGA_INDEX, REG_CURSOR_START);
    outb(VGA_DATA, (uint8_t)((inb(VGA_DATA) & 0xC0) | 14));
    outb(VGA_INDEX, REG_CURSOR_END);
    outb(VGA_DATA, (uint8_t)((inb(VGA_DATA) & 0xE0) | 15));
}

/* Move every row up by one (row 1 -> row 0, row 2 -> row 1, ...), then
 * blank the bottom row. The top line is lost, exactly like a terminal. */
static void scroll(void)
{
    for (size_t i = 0; i < (VGA_HEIGHT - 1) * VGA_WIDTH; i++)
        screen[i] = screen[i + VGA_WIDTH];

    for (size_t x = 0; x < VGA_WIDTH; x++)
        screen[(VGA_HEIGHT - 1) * VGA_WIDTH + x] = cell(' ', current_colour);

    row = VGA_HEIGHT - 1;
}

void vga_set_colour(enum vga_colour text, enum vga_colour background)
{
    current_colour = (uint8_t)(text | (background << 4));
}

void vga_clear(void)
{
    for (size_t i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++)
        screen[i] = cell(' ', current_colour);
    row = 0;
    column = 0;
    move_cursor();
}

void vga_init(void)
{
    vga_set_colour(LIGHT_GREY, BLACK);
    enable_cursor();
    vga_clear();
}

void vga_putc(char c)
{
    if (c == '\n') {                 /* new line: back to the left, down one */
        column = 0;
        row++;
    } else if (c == '\r') {          /* carriage return: back to the left only */
        column = 0;
    } else if (c == '\t') {          /* tab: jump to the next multiple of 8 */
        column = (column + 8) & ~(size_t)7;
    } else if (c == '\b') {          /* backspace: step back one and blank it */
        if (column > 0) {
            column--;
        } else if (row > 0) {        /* at the left edge: go to the end of the line above */
            row--;
            column = VGA_WIDTH - 1;
        } else {
            return;                  /* top-left corner: nowhere to go back to */
        }
        screen[row * VGA_WIDTH + column] = cell(' ', current_colour);
    } else {                         /* a normal character: draw it, step right */
        screen[row * VGA_WIDTH + column] = cell(c, current_colour);
        column++;
    }

    if (column >= VGA_WIDTH) {       /* ran off the right edge: wrap */
        column = 0;
        row++;
    }
    if (row >= VGA_HEIGHT)           /* ran off the bottom: scroll */
        scroll();

    move_cursor();
}

void vga_write(const char *s)
{
    while (*s)
        vga_putc(*s++);
}

/*
 * Draw text at a fixed spot on the screen, without touching the typewriter
 * state: the cursor does not move, the colour setting stays, nothing
 * scrolls. This is how a clock in the corner can update while normal text
 * keeps flowing elsewhere. Text that would run past the right edge is cut
 * off, and a spot below the screen is ignored.
 */
void vga_write_at(size_t at_row, size_t at_col, const char *s,
                  enum vga_colour text, enum vga_colour background)
{
    uint8_t colour = (uint8_t)(text | (background << 4));

    if (at_row >= VGA_HEIGHT)
        return;
    for (; *s && at_col < VGA_WIDTH; s++, at_col++)
        screen[at_row * VGA_WIDTH + at_col] = cell(*s, colour);
}

/* Graphics mode is about to start: copy the screen into the hidden copy
 * and write there from now on. */
void vga_suspend(void)
{
    for (size_t i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++)
        hidden_copy[i] = VGA_MEMORY[i];
    screen = hidden_copy;
}

/* Text mode is back: copy the hidden copy onto the real screen, write
 * there again, and switch the cursor back on. */
void vga_resume(void)
{
    for (size_t i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++)
        VGA_MEMORY[i] = hidden_copy[i];
    screen = VGA_MEMORY;
    enable_cursor();
    move_cursor();
}
