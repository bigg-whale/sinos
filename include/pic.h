/*
 * pic.h: the 8259 PIC (Programmable Interrupt Controller).
 *
 * The PIC is the "receptionist" for hardware. The timer, keyboard, disks
 * and so on each have a wire (an "IRQ line") into the PIC. When a device
 * wants attention, it pulls its wire, and the PIC taps the CPU on the
 * shoulder with an interrupt number.
 *
 * After pic_init(), IRQ 0-15 arrive as interrupts 32-47.
 */

#ifndef SINOS_PIC_H
#define SINOS_PIC_H

#include <stdint.h>

/* The first interrupt number each chip uses after remapping. */
#define PIC_MASTER_OFFSET 32   /* IRQ 0-7  -> interrupts 32-39 */
#define PIC_SLAVE_OFFSET  40   /* IRQ 8-15 -> interrupts 40-47 */

/* Move the IRQs to interrupts 32-47 and mask (silence) all 16 lines. */
void pic_init(void);

/* Let one IRQ line through to the CPU again. */
void pic_unmask(uint8_t irq);

/* Silence one IRQ line. */
void pic_mask(uint8_t irq);

/* Tell the PIC "I'm done with this IRQ, you can send the next one." */
void pic_send_eoi(uint8_t irq);

#endif
