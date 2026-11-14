/*
 * pic.c: the driver for the 8259 PIC (Programmable Interrupt Controller).
 *
 * What the PIC is:
 *   Hardware devices cannot call our code directly. Instead, each one has
 *   a wire (an "IRQ line", IRQ = interrupt request) into the PIC. When the
 *   timer ticks or a key is pressed, the device pulls its wire, and the
 *   PIC interrupts the CPU with a number. Think of a receptionist who
 *   takes calls from many phones and buzzes the boss with "line 1!".
 *
 * Why two chips:
 *   One 8259 chip has only 8 input wires. The original IBM PC/AT needed
 *   more, so a second chip (the "slave") was added, and its output was
 *   plugged into input wire 2 of the first chip (the "master"). So:
 *     master: IRQ 0-7   (IRQ 2 is the cable to the slave)
 *     slave:  IRQ 8-15
 *   Every PC since still pretends to have these two chips.
 *
 * Why remap:
 *   At power-on the master sends IRQ 0-7 as interrupts 8-15. But Intel
 *   reserved 0-31 for CPU exceptions, and 8 is "double fault". So a normal
 *   timer tick would look exactly like a serious CPU error. We reprogram
 *   ("remap") the chips so IRQs use 32-47 instead, right after the
 *   exceptions, where nothing collides.
 */

#include <stdint.h>
#include "pic.h"
#include "io.h"

/* Each chip has two ports: "command" for orders, "data" for settings. */
#define PIC_MASTER_COMMAND 0x20
#define PIC_MASTER_DATA    0x21
#define PIC_SLAVE_COMMAND  0xA0
#define PIC_SLAVE_DATA     0xA1

#define PIC_EOI 0x20   /* the "end of interrupt" command */

/*
 * The PIC is an old, slow chip. Writing to port 0x80 (an unused port that
 * the BIOS once used for debug codes) takes a moment and does nothing
 * else, which gives the PIC time to take in the previous byte.
 */
static inline void io_wait(void)
{
    outb(0x80, 0);
}

void pic_init(void)
{
    /*
     * The chips are set up with four "initialisation command words",
     * ICW1 to ICW4, always sent in this order. Once ICW1 arrives, the chip
     * expects the other three on its data port, one after another.
     */

    /* ICW1 (0x11): "start setting up, and yes, ICW4 is coming too". */
    outb(PIC_MASTER_COMMAND, 0x11); io_wait();
    outb(PIC_SLAVE_COMMAND,  0x11); io_wait();

    /* ICW2: the first interrupt number each chip should use. This line is
     * the actual remap: 32 for the master, 40 for the slave. */
    outb(PIC_MASTER_DATA, PIC_MASTER_OFFSET); io_wait();
    outb(PIC_SLAVE_DATA,  PIC_SLAVE_OFFSET);  io_wait();

    /* ICW3: how the two chips are wired together.
     * Master gets 0x04 = 0000 0100 = "a slave is on wire 2" (one switch
     * per wire). Slave gets 0x02 = "you are plugged into wire 2". */
    outb(PIC_MASTER_DATA, 0x04); io_wait();
    outb(PIC_SLAVE_DATA,  0x02); io_wait();

    /* ICW4 (0x01): "work in 8086 mode", the normal mode for x86 PCs. */
    outb(PIC_MASTER_DATA, 0x01); io_wait();
    outb(PIC_SLAVE_DATA,  0x01); io_wait();

    /*
     * Masking: each chip has an 8-switch "mask" byte on its data port.
     * A switch set to 1 means "ignore this wire": the PIC will not pass
     * that IRQ on to the CPU. 0xFF = all 8 switches on = all silenced.
     * We start with every line silenced and switch on only the ones we
     * have a driver for, using pic_unmask().
     */
    outb(PIC_MASTER_DATA, 0xFF);
    outb(PIC_SLAVE_DATA,  0xFF);
}

void pic_unmask(uint8_t irq)
{
    if (irq >= 8) {
        /* The slave's IRQs reach the CPU through master wire 2, so that
         * wire must be open too, or nothing from the slave gets through. */
        uint8_t slave_mask = inb(PIC_SLAVE_DATA);
        outb(PIC_SLAVE_DATA, slave_mask & ~(1 << (irq - 8)));
        irq = 2;
    }
    /* Read the current switches, turn one off (0 = let through), and
     * write them back, so the other lines stay as they were. */
    uint8_t master_mask = inb(PIC_MASTER_DATA);
    outb(PIC_MASTER_DATA, master_mask & ~(1 << irq));
}

void pic_mask(uint8_t irq)
{
    /* Same idea in reverse: turn one switch on (1 = ignore this wire).
     * We leave the cascade wire (IRQ 2) open, because other slave IRQs
     * may still need it. */
    if (irq >= 8) {
        uint8_t slave_mask = inb(PIC_SLAVE_DATA);
        outb(PIC_SLAVE_DATA, slave_mask | (1 << (irq - 8)));
    } else {
        uint8_t master_mask = inb(PIC_MASTER_DATA);
        outb(PIC_MASTER_DATA, master_mask | (1 << irq));
    }
}

/*
 * EOI = "end of interrupt". After the PIC sends an IRQ, it waits for us
 * to say "I'm done, you can send the next one." Until we do, it will not
 * send another IRQ of that priority or lower, so forgetting EOI makes the
 * timer (and everything else) seem to stop after the first tick.
 *
 * An IRQ from the slave went through BOTH chips, so both need telling.
 */
void pic_send_eoi(uint8_t irq)
{
    if (irq >= 8)
        outb(PIC_SLAVE_COMMAND, PIC_EOI);
    outb(PIC_MASTER_COMMAND, PIC_EOI);
}
