/*
 * serial.c: driver for COM1, the first serial port.
 *
 * A serial port sends data one bit at a time down a wire. The chip that
 * runs it (a "UART") lives at 8 I/O ports starting at 0x3F8. QEMU pretends
 * to have one and forwards whatever we send to your terminal.
 *
 * To send a byte we wait until the chip says its send buffer is empty,
 * then write the byte to port 0x3F8. That's it: simple on purpose, so it
 * keeps working when fancier parts of the kernel are broken.
 */

#include "serial.h"
#include "io.h"

#define COM1 0x3F8

/* The UART's registers, as offsets from COM1. */
#define DATA        0 /* send/receive a byte (or divisor low byte when DLAB=1) */
#define INT_ENABLE  1 /* which events raise interrupts (or divisor high byte) */
#define FIFO_CTRL   2 /* small hardware queues for sent/received bytes */
#define LINE_CTRL   3 /* data format; bit 7 = DLAB, "next 2 writes are the speed" */
#define MODEM_CTRL  4 /* control wires to the other end */
#define LINE_STATUS 5 /* bit 5 = "ready to accept another byte" */

#define LINE_STATUS_SEND_EMPTY 0x20
#define LINE_STATUS_DATA_READY 0x01 /* bit 0 = "a byte has arrived" */

void serial_init(void)
{
    outb(COM1 + INT_ENABLE, 0x00);  /* no interrupts: we'll just wait and check */
    outb(COM1 + LINE_CTRL,  0x80);  /* DLAB on: the next two writes set the speed */
    outb(COM1 + DATA,       0x03);  /* speed divisor = 3 -> 115200 / 3 = 38400 bits/s */
    outb(COM1 + INT_ENABLE, 0x00);  /*   (divisor high byte = 0) */
    outb(COM1 + LINE_CTRL,  0x03);  /* DLAB off; 8 data bits, no parity, 1 stop bit */
    outb(COM1 + FIFO_CTRL,  0xC7);  /* turn on and empty the queues */
    outb(COM1 + MODEM_CTRL, 0x03);  /* "I'm here and ready" signals on */
}

void serial_putc(char c)
{
    if (c == '\n')                  /* terminals want "\r\n" to start a new line */
        serial_putc('\r');

    /* Polling: keep asking "are you ready?" until the chip says yes. */
    while ((inb(COM1 + LINE_STATUS) & LINE_STATUS_SEND_EMPTY) == 0)
        ;
    outb(COM1 + DATA, (uint8_t)c);
}

void serial_write(const char *s)
{
    while (*s)
        serial_putc(*s++);
}

/*
 * Look in the UART's "in tray". If bit 0 of the line status says a byte
 * has arrived, take it. If not, say -1 and do not wait. This is how a test
 * script can type into the shell: pipe text into QEMU's -serial stdio.
 */
int serial_getchar(void)
{
    if ((inb(COM1 + LINE_STATUS) & LINE_STATUS_DATA_READY) == 0)
        return -1;
    return inb(COM1 + DATA);
}
