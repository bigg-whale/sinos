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

/* Sign up for IRQ 1 and let that wire through the PIC. */
void keyboard_init(void);

/* Take the next typed character out of the waiting line. Returns it
 * (0..255), or -1 if nothing has been typed. Never waits. Enter and
 * Backspace arrive as '\n' and '\b', like any other character. If the
 * line fills up (128 chars), new keys are dropped. */
int keyboard_getchar(void);

#endif
