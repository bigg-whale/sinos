/*
 * gfx.c: switching the VGA card between text mode and pixel graphics
 * (mode 13h, 320 x 200, 256 colours), plus a tiny drawing library.
 *
 * How do you change the screen mode without the BIOS?
 *   The BIOS has a helper for it (int 0x10), but it only works in 16-bit
 *   real mode, and SinOS runs in 32-bit protected mode. So we do what the
 *   BIOS does: write the right numbers into the VGA card's registers.
 *   A screen mode is just a long list of settings: how many pixels per
 *   line, how many lines, when the electron beam goes back to the left,
 *   how memory is laid out... Like the settings menu of a TV, with about
 *   60 knobs. We keep two complete lists below (one per mode) and turn
 *   every knob to the value in the list.
 *
 *   Because this is plain kernel code, it works the same no matter who
 *   loaded the kernel: GRUB or our own bootloader.
 *
 * The four memory "planes" and the font:
 *   The VGA card's 256 KiB of memory is split into 4 planes of 64 KiB.
 *   In text mode, plane 0 holds the characters, plane 1 their colours,
 *   and plane 2 the FONT: the picture of every letter, 32 bytes each.
 *   Mode 13h uses all four planes for pixels, so drawing would wipe the
 *   font. We copy the font out of plane 2 first, and write it back when we
 *   return to text mode. Bonus: that saved font is what we use to draw
 *   text in graphics mode too.
 *
 * The palette:
 *   A pixel is one byte, a colour NUMBER. The card's DAC turns that number
 *   into red/green/blue (6 bits each, 0-63). We save the 256 entries, set
 *   0-15 to the 16 text-mode colours, and put the old ones back on exit.
 */

#include "gfx.h"
#include "vga.h"
#include "io.h"
#include "string.h"
#include <stddef.h>

/* VGA register ports. Most use "index then data": write which register,
 * then its new value. */
#define MISC_WRITE  0x3C2
#define SEQ_INDEX   0x3C4   /* sequencer: memory/plane access */
#define SEQ_DATA    0x3C5
#define GC_INDEX    0x3CE   /* graphics controller: how reads/writes work */
#define GC_DATA     0x3CF
#define CRTC_INDEX  0x3D4   /* CRT controller: timing, sizes, cursor */
#define CRTC_DATA   0x3D5
#define AC_PORT     0x3C0   /* attribute controller: index AND data on one port */
#define INPUT_STAT  0x3DA   /* reading it resets the AC's index/data flip-flop */
#define DAC_READ    0x3C7
#define DAC_WRITE   0x3C8
#define DAC_DATA    0x3C9

#define VGA_PIXELS ((volatile uint8_t *)0xA0000)
#define FONT_BYTES (256 * 32)   /* 256 characters, 32 bytes per slot */

/*
 * The two lists of knob settings. These are the standard values (the same
 * ones the BIOS uses). Order: misc, 5 sequencer, 25 CRTC, 9 graphics
 * controller, 21 attribute controller.
 */
static const uint8_t mode_13h[] = {
    0x63,
    0x03, 0x01, 0x0F, 0x00, 0x0E,
    0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0xBF, 0x1F, 0x00, 0x41, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x9C, 0x0E, 0x8F, 0x28, 0x40, 0x96, 0xB9, 0xA3,
    0xFF,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x05, 0x0F, 0xFF,
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,
    0x0C, 0x0D, 0x0E, 0x0F, 0x41, 0x00, 0x0F, 0x00, 0x00,
};

static const uint8_t mode_text_80x25[] = {
    0x67,
    0x03, 0x00, 0x03, 0x00, 0x02,
    0x5F, 0x4F, 0x50, 0x82, 0x55, 0x81, 0xBF, 0x1F, 0x00, 0x4F, 0x0D, 0x0E,
    0x00, 0x00, 0x00, 0x50, 0x9C, 0x0E, 0x8F, 0x28, 0x1F, 0x96, 0xB9, 0xA3,
    0xFF,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x0E, 0x00, 0xFF,
    0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x14, 0x07, 0x38, 0x39, 0x3A, 0x3B,
    0x3C, 0x3D, 0x3E, 0x3F, 0x0C, 0x00, 0x0F, 0x08, 0x00,
};

/* The 16 text-mode colours as DAC values (red, green, blue; 0-63 each). */
static const uint8_t text_colours[16][3] = {
    {0, 0, 0},    {0, 0, 42},   {0, 42, 0},   {0, 42, 42},
    {42, 0, 0},   {42, 0, 42},  {42, 21, 0},  {42, 42, 42},
    {21, 21, 21}, {21, 21, 63}, {21, 63, 21}, {21, 63, 63},
    {63, 21, 21}, {63, 21, 63}, {63, 63, 21}, {63, 63, 63},
};

static uint8_t saved_font[FONT_BYTES];
static uint8_t saved_palette[256 * 3];
static uint8_t back_buffer[GFX_WIDTH * GFX_HEIGHT];
static int     in_graphics;

static void seq(uint8_t i, uint8_t v) { outb(SEQ_INDEX, i); outb(SEQ_DATA, v); }
static void gc(uint8_t i, uint8_t v)  { outb(GC_INDEX, i);  outb(GC_DATA, v); }

/* Turn every knob to the values in one of the lists above. */
static void write_registers(const uint8_t *r)
{
    outb(MISC_WRITE, *r++);

    for (uint8_t i = 0; i < 5; i++)
        seq(i, *r++);

    /* CRTC registers 0-7 are write-protected (bit 7 of register 0x11) so a
     * buggy program cannot set timings that hurt an old monitor. Unlock
     * them, and keep them unlocked while we write the new list. */
    outb(CRTC_INDEX, 0x03); outb(CRTC_DATA, inb(CRTC_DATA) | 0x80);
    outb(CRTC_INDEX, 0x11); outb(CRTC_DATA, inb(CRTC_DATA) & 0x7F);
    for (uint8_t i = 0; i < 25; i++) {
        uint8_t v = *r++;
        if (i == 0x03) v |= 0x80;
        if (i == 0x11) v &= 0x7F;
        outb(CRTC_INDEX, i);
        outb(CRTC_DATA, v);
    }

    for (uint8_t i = 0; i < 9; i++)
        gc(i, *r++);

    /* The attribute controller has ONE port for index and data, and a
     * flip-flop that says which one comes next. Reading INPUT_STAT resets
     * it to "index". */
    for (uint8_t i = 0; i < 21; i++) {
        (void)inb(INPUT_STAT);
        outb(AC_PORT, i);
        outb(AC_PORT, *r++);
    }
    /* Bit 5 of the index = "done, show the picture again". */
    (void)inb(INPUT_STAT);
    outb(AC_PORT, 0x20);
}

/* Make plane 2 (the font) reachable as plain bytes at 0xA0000, without
 * the text-mode tricks (odd/even) that normally hide it. */
static void open_plane2(void)
{
    seq(0x02, 0x04);   /* writes go to plane 2 only */
    seq(0x04, 0x06);   /* plain sequential memory, no odd/even */
    gc(0x04, 0x02);    /* reads come from plane 2 */
    gc(0x05, 0x00);    /* plain read/write mode */
    gc(0x06, 0x04);    /* memory window = 0xA0000, 64 KiB */
}

/* Undo open_plane2(): back to normal text-mode access at 0xB8000. */
static void close_plane2(void)
{
    seq(0x02, 0x03);
    seq(0x04, 0x02);
    gc(0x04, 0x00);
    gc(0x05, 0x10);
    gc(0x06, 0x0E);
}

void gfx_enter(void)
{
    if (in_graphics)
        return;

    vga_suspend();                       /* text output -> hidden copy */

    open_plane2();                       /* copy the font out */
    for (size_t i = 0; i < FONT_BYTES; i++)
        saved_font[i] = VGA_PIXELS[i];
    close_plane2();

    outb(DAC_READ, 0);                   /* copy the palette out */
    for (size_t i = 0; i < sizeof(saved_palette); i++)
        saved_palette[i] = inb(DAC_DATA);

    write_registers(mode_13h);

    outb(DAC_WRITE, 0);                  /* colours 0-15 = text colours */
    for (size_t i = 0; i < 16; i++)
        for (size_t c = 0; c < 3; c++)
            outb(DAC_DATA, text_colours[i][c]);

    in_graphics = 1;
    gfx_clear(0);
    gfx_present();
}

void gfx_leave(void)
{
    if (!in_graphics)
        return;

    write_registers(mode_text_80x25);

    open_plane2();                       /* put the font back */
    for (size_t i = 0; i < FONT_BYTES; i++)
        VGA_PIXELS[i] = saved_font[i];
    close_plane2();

    outb(DAC_WRITE, 0);                  /* put the palette back */
    for (size_t i = 0; i < sizeof(saved_palette); i++)
        outb(DAC_DATA, saved_palette[i]);

    in_graphics = 0;
    vga_resume();                        /* hidden copy -> screen */
}

int gfx_active(void)
{
    return in_graphics;
}

/* ---------- the drawing library (all into the back buffer) ---------- */

void gfx_clear(uint8_t colour)
{
    memset(back_buffer, colour, sizeof(back_buffer));
}

void gfx_put_pixel(int x, int y, uint8_t colour)
{
    if (x < 0 || y < 0 || x >= GFX_WIDTH || y >= GFX_HEIGHT)
        return;                          /* off the screen: ignore */
    back_buffer[y * GFX_WIDTH + x] = colour;
}

void gfx_fill_rect(int x, int y, int w, int h, uint8_t colour)
{
    /* Cut the rectangle down to the part that is on the screen. */
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > GFX_WIDTH)  w = GFX_WIDTH - x;
    if (y + h > GFX_HEIGHT) h = GFX_HEIGHT - y;
    if (w <= 0 || h <= 0)
        return;

    for (int row = y; row < y + h; row++)
        memset(&back_buffer[row * GFX_WIDTH + x], colour, (size_t)w);
}

/*
 * One character from the saved font. Each character has a 32-byte slot;
 * the first 16 bytes are its 16 rows. In each row byte, bit 7 is the
 * left-most pixel. A 1 bit = ink, a 0 bit = leave the background alone.
 */
void gfx_draw_char(int x, int y, char c, uint8_t colour)
{
    const uint8_t *glyph = &saved_font[(uint8_t)c * 32];
    for (int row = 0; row < GFX_FONT_H; row++)
        for (int col = 0; col < GFX_FONT_W; col++)
            if (glyph[row] & (0x80 >> col))
                gfx_put_pixel(x + col, y + row, colour);
}

void gfx_draw_text(int x, int y, const char *s, uint8_t colour)
{
    int start_x = x;
    for (; *s; s++) {
        if (*s == '\n') {
            x = start_x;
            y += GFX_FONT_H;
            continue;
        }
        gfx_draw_char(x, y, *s, colour);
        x += GFX_FONT_W;
    }
}

void gfx_present(void)
{
    if (!in_graphics)
        return;
    for (size_t i = 0; i < sizeof(back_buffer); i++)
        VGA_PIXELS[i] = back_buffer[i];
}
