/*
 * keyboard.h: the keyboard driver's interface.
 *
 * After keyboard_init(), every key you press is turned into a character
 * and put in a small waiting line (a buffer of 128 characters). Nothing is
 * printed by the driver itself. Whoever wants typed text asks for it with
 * keyboard_getchar(). The keyboard taps the CPU on the shoulder (IRQ 1)
 * whenever a key goes down or comes up, so no one has to watch it.
 */

#ifndef SINOS_KEYBOARD_H
#define SINOS_KEYBOARD_H

/* Special codes. Esc gives 27. The four arrow keys give codes above 127,
 * so they can never be mistaken for a typed letter. */
#define KEY_ESC   27
#define KEY_UP    0x80
#define KEY_DOWN  0x81
#define KEY_LEFT  0x82
#define KEY_RIGHT 0x83

/* Sign up for IRQ 1 and let that wire through the PIC. */
void keyboard_init(void);

/* Take the next typed character out of the waiting line. Returns it
 * (0..255), or -1 if nothing has been typed. Never waits. Enter and
 * Backspace arrive as '\n' and '\b', like any other character. If the
 * line fills up (128 chars), new keys are dropped. */
int keyboard_getchar(void);

#endif
