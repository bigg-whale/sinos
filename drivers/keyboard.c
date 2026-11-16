/*
 * keyboard.c: the keyboard driver.
 *
 * What a scancode is:
 *   When you press a key, the keyboard does NOT send the letter 'a'. It
 *   sends the number of the KEY. "Key number 30 went down." That is all it
 *   knows. The keyboard has no idea about layouts (QWERTY, AZERTY), about
 *   Shift, or about languages. The same physical key could be 'a', 'A' or
 *   'q' on another layout. It is the OS that decides what the number means.
 *   That decision is this file's job.
 *
 *   Think of a piano. Pressing a key sends "key 40 went down". Whether
 *   that is a C or a D is up to the music sheet, not the piano key.
 *
 * Why there is a press code AND a release code:
 *   When a key goes down, the keyboard sends its number. When the key comes
 *   back up, it sends the same number with the top bit (0x80) switched on.
 *   Why both? Because that is how we know a key is being HELD. Shift does
 *   nothing on its own. We see "Shift down", remember it, and every letter
 *   that arrives until we see "Shift up" is a capital.
 *
 * This is interrupt driven:
 *   No code in SinOS ever sits in a loop asking "has a key been pressed
 *   yet?" (that would be polling). The CPU does its own thing, or sleeps
 *   in hlt. When a key moves, the keyboard pulls IRQ 1, the PIC passes it
 *   on, and the CPU runs keyboard_handler() below. Then it goes back to
 *   what it was doing, like putting down the spoon to answer the phone.
 *
 * Where the characters go:
 *   The handler does NOT print anything. It drops each character into a
 *   small waiting line (a ring buffer). Whoever wants input, like the
 *   shell, picks characters up later with keyboard_getchar(). Think of a
 *   mailbox: the postman (the interrupt) drops letters in at any moment,
 *   and you (the shell) empty it when you have time.
 *
 * Scancode set: "set 1", which is what the PC keyboard controller hands us
 * by default (it translates for us). Layout: US QWERTY.
 */

#include <stdint.h>
#include "keyboard.h"
#include "idt.h"
#include "pic.h"
#include "io.h"

/* The keyboard controller's data port: the scancode waits here. */
#define KBD_DATA_PORT 0x60

/* A few special scancodes (press versions). */
#define SC_LSHIFT   0x2A
#define SC_RSHIFT   0x36
#define SC_CAPSLOCK 0x3A
#define SC_EXTENDED 0xE0   /* "an extended key follows" (arrows, etc.) */
#define SC_RELEASE  0x80   /* top bit set = the key was released */

/*
 * Lookup table 1: what each key makes when Shift is NOT held.
 * The index is the scancode. Entry 30 (0x1E) is 'a' because the keyboard
 * says "key number 30" when the A key goes down. A 0 means "this key has
 * no character" (Ctrl, Alt, F-keys, and so on), so we ignore it.
 * Only the first 58 keys (0x00 to 0x39) matter to us.
 */
static const char scancode_normal[58] = {
    0,    27,  '1', '2', '3', '4', '5', '6',   /* 0x00 - 0x07 (0x01 is Esc = 27) */
    '7',  '8', '9', '0', '-', '=', '\b', '\t', /* 0x08 - 0x0F */
    'q',  'w', 'e', 'r', 't', 'y', 'u', 'i',   /* 0x10 - 0x17 */
    'o',  'p', '[', ']', '\n', 0,  'a', 's',   /* 0x18 - 0x1F (0x1D is Ctrl) */
    'd',  'f', 'g', 'h', 'j', 'k', 'l', ';',   /* 0x20 - 0x27 */
    '\'', '`', 0,  '\\', 'z', 'x', 'c', 'v',   /* 0x28 - 0x2F (0x2A is L-Shift) */
    'b',  'n', 'm', ',', '.', '/', 0,  '*',    /* 0x30 - 0x37 (0x36 is R-Shift) */
    0,    ' '                                  /* 0x38 - 0x39 (0x38 is Alt) */
};

/* Lookup table 2: the same keys when Shift IS held. */
static const char scancode_shifted[58] = {
    0,    27,  '!', '@', '#', '$', '%', '^',
    '&',  '*', '(', ')', '_', '+', '\b', '\t',
    'Q',  'W', 'E', 'R', 'T', 'Y', 'U', 'I',
    'O',  'P', '{', '}', '\n', 0,  'A', 'S',
    'D',  'F', 'G', 'H', 'J', 'K', 'L', ':',
    '"',  '~', 0,  '|', 'Z', 'X', 'C', 'V',
    'B',  'N', 'M', '<', '>', '?', 0,  '*',
    0,    ' '
};

/*
 * The driver's memory. The keyboard reports each key on its own, so WE
 * have to remember the state in between: is Shift down right now? Is Caps
 * Lock switched on? These change inside the interrupt handler, so they are
 * volatile, same reason as the timer's tick counter.
 */
static volatile uint8_t shift_down;     /* 1 while either Shift key is held */
static volatile uint8_t caps_lock_on;   /* flips on every Caps Lock press */
static volatile uint8_t ext_next;       /* 1 after an 0xE0 prefix byte */

/*
 * The mailbox: a ring buffer of 128 characters.
 *
 * Picture a round clock face with 128 slots. "head" is where the next
 * character will be put (the interrupt moves it). "tail" is where the next
 * character will be taken from (the reader moves it). When a hand reaches
 * the end it jumps back to slot 0, so the buffer never runs out of room as
 * long as the reader keeps up. head == tail means empty. We always keep
 * one slot unused, so "head one step behind tail" means full.
 *
 * Why this is safe: only the interrupt handler writes "head", and only
 * keyboard_getchar() writes "tail". Each hand has one owner. On top of
 * that, keyboard_getchar() switches interrupts off while it looks, so the
 * handler can never run half way through a read.
 */
#define KBD_BUF_SIZE 128
static volatile char     kbd_buf[KBD_BUF_SIZE];
static volatile uint32_t kbd_head;   /* next free slot (written by the interrupt) */
static volatile uint32_t kbd_tail;   /* next char to read (written by the reader) */

/* Put one char in the mailbox. If it is full, the char is dropped. */
static void kbd_push(char c)
{
    uint32_t next = (kbd_head + 1) % KBD_BUF_SIZE;
    if (next == kbd_tail)
        return;                      /* full: drop it, like a full mailbox */
    kbd_buf[kbd_head] = c;
    kbd_head = next;
}

int keyboard_getchar(void)
{
    int result = -1;                 /* -1 means "mailbox is empty" */
    uint32_t flags = irq_save();     /* no interrupt while we peek */
    if (kbd_tail != kbd_head) {
        result = (unsigned char)kbd_buf[kbd_tail];
        kbd_tail = (kbd_tail + 1) % KBD_BUF_SIZE;
    }
    irq_restore(flags);
    return result;
}

static int is_letter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/* Runs once for every byte the keyboard sends (a press or a release). */
static void keyboard_handler(struct registers *r)
{
    (void)r; /* we only need the scancode, not the CPU snapshot */

    /*
     * Read the scancode. Reading port 0x60 does two jobs: it gives us the
     * number, AND it tells the keyboard controller "got it, you may send
     * the next one". If we skipped this read, the keyboard would go quiet.
     */
    uint8_t scancode = inb(KBD_DATA_PORT);

    /*
     * Extended keys (arrows, Right Ctrl, Delete, ...) send 0xE0 first and
     * then a second byte. We only use the four arrow keys. After the 0xE0
     * we remember "the next byte is the extended one". When it comes, an
     * arrow press becomes a special code (KEY_UP, ...). Every other
     * extended byte is thrown away, and so is the release of an arrow
     * (top bit set). That also drops the fake Shift bytes (0xE0 0x2A)
     * some keyboards send, so they can never change Shift.
     */
    if (scancode == SC_EXTENDED) {
        ext_next = 1;
        return;
    }
    if (ext_next) {
        ext_next = 0;
        if (scancode == 0x48)      kbd_push((char)KEY_UP);
        else if (scancode == 0x50) kbd_push((char)KEY_DOWN);
        else if (scancode == 0x4B) kbd_push((char)KEY_LEFT);
        else if (scancode == 0x4D) kbd_push((char)KEY_RIGHT);
        return;
    }

    /* Split the byte: top bit = released or pressed, other 7 bits = which key. */
    int released = (scancode & SC_RELEASE) != 0;
    uint8_t key = scancode & (uint8_t)~SC_RELEASE;

    /* Shift: held means "down on press, up on release". */
    if (key == SC_LSHIFT || key == SC_RSHIFT) {
        shift_down = !released;
        return;
    }

    /* Caps Lock: it is a switch, so it flips on each PRESS. The release
     * does nothing, or it would flip twice per tap and cancel itself. */
    if (key == SC_CAPSLOCK) {
        if (!released)
            caps_lock_on = !caps_lock_on;
        return;
    }

    /* For every other key we only care about the moment it goes DOWN. */
    if (released)
        return;

    /* Keys beyond our table have no character (F-keys, keypad, ...). */
    if (key >= sizeof(scancode_normal))
        return;

    /*
     * Translate. Shift picks the shifted table for every key. Caps Lock is
     * different: it only flips LETTERS (a digit stays a digit). So for a
     * letter we use the shifted table when exactly one of Shift and Caps
     * Lock is on. With both on they cancel out and we get lowercase.
     */
    char c = scancode_normal[key];
    int use_shifted = shift_down;
    if (is_letter(c))
        use_shifted = shift_down ^ caps_lock_on;
    if (use_shifted)
        c = scancode_shifted[key];

    if (c == 0)
        return; /* a key with no character, such as Ctrl or Alt */

    /* Hand it to the mailbox. The shell will echo it when it picks it up. */
    kbd_push(c);
}

void keyboard_init(void)
{
    /* Sign up for IRQ 1, then let that wire through the PIC. */
    irq_install_handler(1, keyboard_handler);
    pic_unmask(1);
}
