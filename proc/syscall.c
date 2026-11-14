/*
 * syscall.c: the kernel side of system calls.
 *
 * Real-world picture: a bank counter. Customers (ring-3 programs) cannot
 * walk into the vault. They hand a slip through the window (int 0x80) and
 * the teller (this file) reads it, CHECKS it, and does the work.
 *
 * The slip is the program's registers, saved by isr_common:
 *   r->eax = which system call
 *   r->ebx, r->ecx, r->edx = arguments
 * The answer is written into r->eax. When isr_common restores the
 * registers and runs iret, the program finds the answer in eax.
 *
 * The rule that matters most: NEVER trust what the program sent. A
 * pointer from a program is just a number, and it may point into kernel
 * memory. The kernel is allowed to read kernel memory, so if it used the
 * pointer blindly, the program could make the kernel do what the program
 * itself is forbidden to do. That trick is the root of many "privilege
 * escalation" attacks. So sys_write checks the pointer first.
 *
 * System calls run with interrupts off (the IDT line is an interrupt
 * gate), so the timer cannot cut one in half.
 */

#include <stdint.h>
#include "syscall.h"
#include "idt.h"
#include "task.h"
#include "paging.h"
#include "kprintf.h"

/* The most text one write may print. Keeps the time with interrupts off
 * short. A program with more text simply calls write again. */
#define WRITE_MAX 1024

static uint32_t sys_write(uint32_t text, uint32_t len)
{
    if (len > WRITE_MAX)
        len = WRITE_MAX;

    /* Is every byte of the text in memory the PROGRAM may use? */
    if (!paging_user_ok(text, len))
        return (uint32_t)-1;

    const char *s = (const char *)text;
    for (uint32_t i = 0; i < len; i++)
        kprintf("%c", s[i]);
    return len;
}

void syscall_dispatch(struct registers *r)
{
    struct task *t = task_current();

    switch (r->eax) {
    case SYS_EXIT:
        kprintf("[Task %u '%s' exited with code %d]\n",
                t->id, t->name, (int32_t)r->ebx);
        task_exit();            /* never returns */

    case SYS_WRITE:
        r->eax = sys_write(r->ebx, r->ecx);
        break;

    case SYS_SLEEP:
        task_sleep(r->ebx);     /* other tasks run; we continue here later */
        r->eax = 0;
        break;

    case SYS_GETPID:
        r->eax = t->id;
        break;

    default:
        r->eax = (uint32_t)-1;  /* no such system call */
        break;
    }
}
