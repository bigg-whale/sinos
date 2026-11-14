/*
 * idt.h: the Interrupt Descriptor Table.
 *
 * The IDT is a list of 256 lines. Line N says: "when interrupt number N
 * happens, run the function at this address."
 *
 *   0  - 31   CPU exceptions (divide by zero, page fault, ...)
 *   32 - 47   hardware interrupts (timer, keyboard, ...), via the PIC
 */

#ifndef SINOS_IDT_H
#define SINOS_IDT_H

#include <stdint.h>

/*
 * A snapshot of the CPU at the moment an interrupt fired. isr.asm builds
 * this on the stack and hands isr_handler() a pointer to it.
 *
 * The order must match the pushes in isr.asm. The LAST thing pushed is
 * the FIRST field here, because the stack grows downwards.
 */
struct registers {
    uint32_t gs, fs, es, ds;                         /* pushed by isr_common */
    uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax; /* pushed by "pusha" */
    uint32_t int_no, err_code;                       /* pushed by the stub */
    uint32_t eip, cs, eflags;                        /* pushed by the CPU */
    uint32_t user_esp, user_ss;   /* pushed by the CPU ONLY when the
                                     interrupt came from ring 3 (it switched
                                     stacks). Garbage otherwise: check
                                     from_user(r) first. */
};

/* Did this interrupt cut into a ring-3 program? The low two bits of the
 * saved CS are the ring the code was running in. */
static inline int from_user(const struct registers *r)
{
    return (r->cs & 3) == 3;
}

/* Fill in the IDT and tell the CPU to use it. */
void idt_init(void);

/*
 * A hardware interrupt handler: a C function that takes the CPU snapshot
 * and returns nothing. Drivers (timer, keyboard, ...) write one of these.
 */
typedef void (*irq_handler_t)(struct registers *r);

/* "When IRQ line irq (0-15) fires, call this function." */
void irq_install_handler(uint8_t irq, irq_handler_t handler);

/*
 * "When CPU exception n (0-31) happens, call this function instead of the
 * default panic." The page fault handler (exception 14) uses this.
 * Exceptions nobody has claimed keep the default: print a panic screen.
 */
void isr_install_handler(uint8_t n, irq_handler_t handler);

#endif
