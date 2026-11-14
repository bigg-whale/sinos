/*
 * idt.c: builds the Interrupt Descriptor Table and handles interrupts.
 *
 * Without an IDT, any CPU error (like dividing by zero) becomes a "triple
 * fault" and the machine silently reboots. With one, the CPU runs OUR
 * function, and we can say what went wrong.
 *
 * The same table also routes hardware interrupts (IRQs) from the PIC,
 * which arrive as interrupts 32-47, to driver functions.
 */

#include <stdint.h>
#include "idt.h"
#include "gdt.h"
#include "pic.h"
#include "kprintf.h"
#include "task.h"
#include "syscall.h"

/*
 * One line of the table: 8 bytes, in the layout the CPU expects. Like the
 * GDT, the handler's address is chopped into two halves.
 */
struct idt_entry {
    uint16_t offset_low;   /* handler address, lowest 16 bits */
    uint16_t selector;     /* which GDT segment the handler's code is in */
    uint8_t  zero;         /* always 0 */
    uint8_t  type_attr;    /* what kind of entry, and who may trigger it */
    uint16_t offset_high;  /* handler address, top 16 bits */
} __attribute__((packed));

/* What we hand to the CPU: "the table is this big and lives here". */
struct idt_pointer {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

static struct idt_entry   idt[256];
static struct idt_pointer idt_ptr;

/* The addresses of the 48 stubs in isr.asm (32 exceptions + 16 IRQs). */
extern const uint32_t isr_stub_table[48];

/* The system call stub in isr.asm. */
extern void isr128(void);

/*
 * One slot per IRQ line. A slot holds the driver function to call, or 0
 * (NULL) if no driver has asked for that line yet. "static" variables
 * start out as all zeros, so every slot begins empty.
 */
static irq_handler_t irq_handlers[16];

/*
 * One slot per CPU exception (0-31), same idea as irq_handlers above. An
 * empty slot means "use the default": panic. A filled slot means a
 * specific function wants to deal with that exception itself.
 */
static irq_handler_t exception_handlers[32];

/*
 * Remembers which unhandled IRQ lines we have already reported, so the
 * log says it once instead of 18 times a second for the timer.
 */
static uint8_t irq_reported[16];

/* Intel's names for exceptions 0-31. */
static const char *const exception_names[32] = {
    "Divide error (divide by zero)",
    "Debug",
    "Non-maskable interrupt",
    "Breakpoint",
    "Overflow",
    "Bound range exceeded",
    "Invalid opcode (not a real instruction)",
    "Device not available",
    "Double fault",
    "Coprocessor segment overrun",
    "Invalid TSS",
    "Segment not present",
    "Stack-segment fault",
    "General protection fault",
    "Page fault",
    "Reserved",
    "x87 floating-point error",
    "Alignment check",
    "Machine check",
    "SIMD floating-point error",
    "Virtualization exception",
    "Control protection exception",
    "Reserved", "Reserved", "Reserved", "Reserved", "Reserved", "Reserved",
    "Hypervisor injection exception",
    "VMM communication exception",
    "Security exception",
    "Reserved",
};

/* Fill in one line: "interrupt n -> run the code at this address". */
static void idt_set_entry(int n, uint32_t handler, uint8_t type_attr)
{
    idt[n].offset_low  = handler & 0xFFFF;
    idt[n].offset_high = (handler >> 16) & 0xFFFF;
    idt[n].selector    = GDT_KERNEL_CODE;   /* 0x08: this is why GDT came first */
    idt[n].zero        = 0;
    /* 0x8E = 1000 1110 = present, ring 0, "32-bit interrupt gate".
     * "Interrupt gate" means: switch other interrupts off while this
     * handler runs, so handlers do not pile up on each other.
     *
     * 0xEE = 1110 1110 = the same, but "ring 3 may trigger it with the
     * int instruction". Only the system call line uses that. For every
     * other line, a ring-3 "int N" is refused by the CPU (general
     * protection fault), so a program cannot fake a timer tick or a
     * page fault. */
    idt[n].type_attr   = type_attr;
}

void idt_init(void)
{
    /* Lines 0-31: the CPU exceptions. Lines 32-47: the hardware interrupts.
     * Lines 48-255 stay empty (all zeros, which the CPU reads as "not
     * present"). */
    for (int i = 0; i < 48; i++)
        idt_set_entry(i, isr_stub_table[i], 0x8E);

    /* Line 128 (0x80): the system call door, open to ring 3. */
    idt_set_entry(SYSCALL_VECTOR, (uint32_t)isr128, 0xEE);

    idt_ptr.limit = sizeof(idt) - 1;
    idt_ptr.base  = (uint32_t)&idt;

    /* lidt: "CPU, your interrupt table is this one." */
    __asm__ volatile ("lidt %0" : : "m"(idt_ptr));
}

void irq_install_handler(uint8_t irq, irq_handler_t handler)
{
    if (irq < 16)
        irq_handlers[irq] = handler;
}

void isr_install_handler(uint8_t n, irq_handler_t handler)
{
    if (n < 32)
        exception_handlers[n] = handler;
}

/*
 * A hardware interrupt arrived (interrupt 32-47). Find the driver for it,
 * run it, then tell the PIC we are finished.
 */
static void irq_dispatch(struct registers *r)
{
    uint8_t irq = r->int_no - PIC_MASTER_OFFSET;   /* 32-47 -> IRQ 0-15 */

    /*
     * Tell the PIC "done, next call please" BEFORE running the handler.
     * Always, even with no handler: otherwise the PIC waits forever and
     * never sends this IRQ (or any lower-priority one) again.
     *
     * Why before: the timer handler may switch to another task, and then
     * the code after the handler does not run until this task gets the
     * CPU back. An EOI sent late would freeze the timer meanwhile. It is
     * safe to send it early, because interrupts stay switched off until
     * the handler is finished (the IDT entries are "interrupt gates").
     */
    pic_send_eoi(irq);

    if (irq_handlers[irq]) {
        irq_handlers[irq](r);
    } else if (!irq_reported[irq]) {
        /* Nobody has claimed this line yet. Say so once, then stay quiet. */
        kprintf("Interrupt %u arrived: IRQ %u (no handler yet)\n",
                r->int_no, irq);
        irq_reported[irq] = 1;
    }
}

/*
 * Called by isr_common in isr.asm for every interrupt. "r" points at the
 * snapshot of the CPU taken when the interrupt fired.
 *
 *   0-31   CPU exceptions: if a function signed up for it (like the page
 *          fault handler), call it. Otherwise it is fatal: say what
 *          happened and stop.
 *   32-47  hardware interrupts: hand over to irq_dispatch().
 *   128    a system call from a ring-3 program: see proc/syscall.c.
 *   other  should never happen, since those IDT lines are empty.
 */
void isr_handler(struct registers *r)
{
    if (r->int_no >= 32 && r->int_no < 48) {
        irq_dispatch(r);
        return;
    }

    if (r->int_no == SYSCALL_VECTOR) {
        syscall_dispatch(r);
        return;
    }

    /*
     * A CPU exception while a RING-3 program was running. The program did
     * something wrong or forbidden. That is the program's problem, not
     * the kernel's: end that one task and carry on. (The same exception
     * in ring 0 is a kernel bug, and still panics below.)
     */
    if (r->int_no < 32 && from_user(r)) {
        struct task *t = task_current();
        kprintf("\n[Task %u '%s' killed: CPU exception %u: %s, at address %x",
                t->id, t->name, r->int_no, exception_names[r->int_no], r->eip);
        if (r->int_no == 14) {
            uint32_t touched;
            __asm__ volatile ("mov %%cr2, %0" : "=r"(touched));
            kprintf(", it tried to %s address %x",
                    (r->err_code & 2) ? "write to" : "read", touched);
        }
        kprintf("]\n");
        task_exit();        /* never returns: the scheduler moves on */
    }

    if (r->int_no < 32 && exception_handlers[r->int_no]) {
        exception_handlers[r->int_no](r);
        return;
    }

    const char *name = r->int_no < 32 ? exception_names[r->int_no]
                                      : "Unknown interrupt";

    panic("CPU exception %u: %s\n"
          "  Happened at address %x (error code %x)\n\n"
          "  eax=%x  ebx=%x  ecx=%x  edx=%x\n"
          "  esi=%x  edi=%x  ebp=%x  eflags=%x",
          r->int_no, name, r->eip, r->err_code,
          r->eax, r->ebx, r->ecx, r->edx,
          r->esi, r->edi, r->ebp, r->eflags);
}
