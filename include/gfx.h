/*
 * gfx.h: pixel graphics (VGA mode 13h) and a tiny drawing library.
 *
 * Mode 13h is the classic 320 x 200 screen with 256 colours. Every pixel
 * is one byte, and the bytes sit in a row at address 0xA0000: pixel (x, y)
 * is byte y * 320 + x. The byte is not a colour itself but a number in the
 * card's colour list (the "palette"), like a paint-by-numbers picture.
 *
 * SinOS normally runs in 80 x 25 text mode. gfx_enter() switches the card
 * to mode 13h by writing its registers directly (no BIOS, so it works the
 * same whether GRUB or our own bootloader started us). gfx_leave() puts
 * text mode back, with the old text and the font, as if nothing happened.
 *
 * Drawing does NOT touch the screen straight away. It goes into a hidden
 * copy of the screen (the "back buffer"), and gfx_present() copies the
 * whole picture to the screen in one go. That stops flicker: you never
 * see a half-drawn frame.
 *
 * Colours 0-15 are set to the same 16 colours as text mode (see vga.h:
 * BLACK, BLUE, ..., WHITE), so you can use those names.
 */

#ifndef SINOS_GFX_H
#define SINOS_GFX_H

#include <stdint.h>

#define GFX_WIDTH   320
#define GFX_HEIGHT  200
#define GFX_FONT_W  8     /* each character is 8 x 16 pixels */
#define GFX_FONT_H  16

/* Switch to 320x200x256. Saves the text screen, the font and the palette
 * first. While in graphics mode, kprintf still reaches the serial port,
 * and text-screen output is kept in a hidden copy. */
void gfx_enter(void);

/* Back to 80x25 text mode, restoring the font, palette and the text. */
void gfx_leave(void);

/* 1 while in graphics mode. */
int gfx_active(void);

/* Drawing into the back buffer. Anything off-screen is clipped. */
void gfx_clear(uint8_t colour);
void gfx_put_pixel(int x, int y, uint8_t colour);
void gfx_fill_rect(int x, int y, int w, int h, uint8_t colour);
/* Text with the VGA card's own built-in 8x16 font. Only the "on" pixels
 * are drawn, so the background shows through. '\n' starts a new line. */
void gfx_draw_char(int x, int y, char c, uint8_t colour);
void gfx_draw_text(int x, int y, const char *s, uint8_t colour);

/* Copy the back buffer to the screen. */
void gfx_present(void);

#endif
