/*
 * kprintf.h: SinOS's own printf, plus panic().
 *
 * kprintf("x = %d, at %x, name %s\n", 42, 0xB8000, "SinOS");
 *
 * Supported blanks:
 *   %d  signed decimal number      %u  unsigned decimal number
 *   %x  hex number, printed 0x...  %c  one character
 *   %s  a string                   %%  a literal percent sign
 *
 * Every character goes to BOTH the screen and the serial port.
 */

#ifndef SINOS_KPRINTF_H
#define SINOS_KPRINTF_H

#include <stdarg.h> /* va_list: comes with the compiler, works freestanding */

void kprintf(const char *fmt, ...);
void kvprintf(const char *fmt, va_list args);

/* Print a fatal error on a red screen and stop the CPU forever. */
void panic(const char *fmt, ...) __attribute__((noreturn));

#endif
