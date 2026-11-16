/*
 * vga.h: the screen driver's interface.
 *
 * The rest of the kernel only ever says "print this character". The
 * driver remembers where the cursor is, wraps, scrolls and moves the
 * blinking cursor, like a typewriter.
 */

#ifndef SINOS_VGA_H
#define SINOS_VGA_H

#include <stdint.h>
#include <stddef.h>

/* The 16 VGA colours. Numbers are fixed by the hardware. */
enum vga_colour {
    BLACK = 0, BLUE = 1, GREEN = 2, CYAN = 3, RED = 4, MAGENTA = 5,
    BROWN = 6, LIGHT_GREY = 7, DARK_GREY = 8, LIGHT_BLUE = 9,
    LIGHT_GREEN = 10, LIGHT_CYAN = 11, LIGHT_RED = 12, LIGHT_MAGENTA = 13,
    YELLOW = 14, WHITE = 15,
};

void vga_init(void);                                   /* clear + show cursor */
void vga_clear(void);                                  /* wipe screen, cursor to top-left */
void vga_set_colour(enum vga_colour text, enum vga_colour background);
void vga_putc(char c);                                 /* print one character */
void vga_write(const char *s);                         /* print a string */

/* Draw a string at (row, col) without moving the cursor or scrolling. */
void vga_write_at(size_t row, size_t col, const char *s,
                  enum vga_colour text, enum vga_colour background);

/* Used by gfx.c around pixel graphics mode: suspend copies the text
 * screen away and sends all output to that copy; resume puts it back. */
void vga_suspend(void);
void vga_resume(void);

#endif
