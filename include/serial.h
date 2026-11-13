/*
 * serial.h: the serial port driver's interface (SinOS's "black box").
 *
 * Everything sent here comes out in your terminal when QEMU runs with
 * -serial stdio, even if the screen is broken.
 */

#ifndef SINOS_SERIAL_H
#define SINOS_SERIAL_H

void serial_init(void);
void serial_putc(char c);
void serial_write(const char *s);

#endif
