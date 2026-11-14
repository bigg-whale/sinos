/*
 * keyboard.h: the keyboard driver's interface.
 *
 * After keyboard_init(), every key you press is turned into a character
 * and printed on the screen (and in the serial log). Nobody has to ask for
 * it: the keyboard taps the CPU on the shoulder (IRQ 1) whenever a key
 * goes down or comes up.
 */

#ifndef SINOS_KEYBOARD_H
#define SINOS_KEYBOARD_H

/* Sign up for IRQ 1 and let that wire through the PIC. */
void keyboard_init(void);

#endif
