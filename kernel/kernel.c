/*
 * kernel.c: the C side of SinOS.
 *
 * Milestone 1: write "Hello from SinOS" straight into the screen's memory.
 *
 * In VGA text mode the screen IS memory: 80 x 25 cells starting at address
 * 0xB8000. Each cell is 2 bytes:
 *   low byte  = the character (ASCII)
 *   high byte = the colour: background in the top 4 bits, text in the bottom 4
 *
 * No printf here: there is no C library underneath us. We are the OS.
 */

#include <stdint.h> /* uint8_t, uint16_t: the compiler gives us these even freestanding */
#include <stddef.h> /* size_t */

#define VGA_WIDTH  80
#define VGA_HEIGHT 25
#define VGA_MEMORY ((volatile uint16_t *)0xB8000)

/* The 16 VGA colours. Numbers are fixed by the hardware. */
enum vga_colour {
    BLACK = 0, BLUE = 1, GREEN = 2, CYAN = 3, RED = 4, MAGENTA = 5,
    BROWN = 6, LIGHT_GREY = 7, DARK_GREY = 8, LIGHT_BLUE = 9,
    LIGHT_GREEN = 10, LIGHT_CYAN = 11, LIGHT_RED = 12, LIGHT_MAGENTA = 13,
    YELLOW = 14, WHITE = 15,
};

/* Pack text colour + background colour into one byte. */
static uint8_t colour(enum vga_colour text, enum vga_colour background)
{
    return (uint8_t)(text | (background << 4));
}

/* Pack a character + colour byte into one 2-byte screen cell. */
static uint16_t cell(char c, uint8_t col)
{
    return (uint16_t)(uint8_t)c | (uint16_t)col << 8;
}

/* Fill every cell with a space, wiping whatever GRUB left on screen. */
static void clear_screen(uint8_t col)
{
    for (size_t i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++)
        VGA_MEMORY[i] = cell(' ', col);
}

/* Write a string starting at (row, column). No wrapping or scrolling yet:
 * that is the screen driver's job in Milestone 2. */
static void write_at(const char *s, size_t row, size_t column, uint8_t col)
{
    size_t i = row * VGA_WIDTH + column; /* 2D grid -> 1D memory position */
    while (*s)
        VGA_MEMORY[i++] = cell(*s++, col);
}

void kernel_main(void)
{
    clear_screen(colour(LIGHT_GREY, BLACK));

    const char *message = "Hello from SinOS";
    size_t len = 16; /* no strlen yet: we write our own in lib/ later */
    write_at(message, 12, (VGA_WIDTH - len) / 2, colour(YELLOW, BLUE));

    write_at("Milestone 1: writing straight into 0xB8000", 14, 19,
             colour(LIGHT_CYAN, BLACK));

    /* Returning drops us back into boot.asm, which halts the CPU. */
}
