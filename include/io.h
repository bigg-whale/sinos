/*
 * io.h: talking to hardware through I/O ports.
 *
 * Besides memory, an x86 CPU has 65,536 numbered "ports": direct lines into
 * chips on the motherboard. The screen's cursor, the serial port, the
 * keyboard and the timer are all controlled this way.
 *
 *   outb(port, value)  send one byte to a port
 *   inb(port)          read one byte from a port
 *
 * C has no words for these CPU instructions, so we use a few lines of
 * inline assembly. "static inline" lets the compiler paste them right
 * where they are used, so there is no function-call cost.
 */

#ifndef SINOS_IO_H
#define SINOS_IO_H

#include <stdint.h>

static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

/*
 * "Do not disturb" for a few lines of code.
 *
 * irq_save() switches interrupts off and returns the CPU's flags as they
 * were before. irq_restore(flags) puts them back. If interrupts were
 * already off, they stay off afterwards, so these can be nested safely.
 * Used around code that must not be cut in half by the timer (which may
 * switch to another task).
 */
static inline uint32_t irq_save(void)
{
    uint32_t flags;
    __asm__ volatile ("pushf; pop %0; cli" : "=r"(flags));
    return flags;
}

static inline void irq_restore(uint32_t flags)
{
    __asm__ volatile ("push %0; popf" : : "r"(flags) : "cc");
}

#endif
