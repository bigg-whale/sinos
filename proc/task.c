/*
 * task.c: tasks and the round-robin scheduler.
 *
 * All tasks sit in a circle (a linked list whose last item points back at
 * the first). "current" is the one on the CPU. To pick the next one, the
 * scheduler walks round the circle from current and takes the first task
 * that is READY.
 *
 * Task 0 is special: it is kernel_main itself, which ends in a "hlt"
 * loop. It is never asleep and never dies, so the scheduler always finds
 * at least one ready task. It is the "idle task": it runs when nobody
 * else wants the CPU.
 *
 * Rule for this whole file: the task list is only touched with
 * interrupts switched OFF. Otherwise the timer could interrupt us halfway
 * through changing the list and then walk a half-changed list.
 */

#include <stdint.h>
#include "task.h"
#include "heap.h"
#include "io.h"
#include "timer.h"
#include "kprintf.h"

/* In switch.asm. */
void switch_context(uint32_t *old_esp, uint32_t new_esp);

static struct task *current;    /* 0 until task_init() has run */
static uint32_t next_id;
static uint32_t alive;          /* tasks that are not dead */

/*
 * Pick the next ready task and switch to it.
 * Must be called with interrupts off.
 */
static void schedule(void)
{
    struct task *prev = current;
    struct task *next = prev->next;

    /* Walk the circle until we find a READY task. If we come all the way
     * round to ourselves, nobody else wants the CPU. */
    while (next != prev && next->state != TASK_READY)
        next = next->next;

    if (next == prev) {
        if (prev->state == TASK_RUNNING)
            return;                     /* keep running, nothing to do */
        /* We are asleep or dead and nobody is ready. Cannot happen, since
         * task 0 is always ready. */
        panic("Scheduler: no task is ready to run.");
    }

    if (prev->state == TASK_RUNNING)
        prev->state = TASK_READY;       /* back in the queue */
    next->state = TASK_RUNNING;
    next->switches++;
    current = next;

    /* We "fall asleep" inside this call. It returns much later, when some
     * other task switches back to prev. */
    switch_context(&prev->esp, next->esp);
}

/*
 * The first thing every new task runs. switch_context "returns" here the
 * first time the task gets the CPU.
 */
static void task_trampoline(void)
{
    /* We got here from inside the timer interrupt, where interrupts are
     * off. A new task has no interrupted code to go back to (no iret), so
     * we switch them on by hand. Without this the timer would never fire
     * again and this task would run forever. */
    __asm__ volatile ("sti");

    current->entry();
    task_exit();
}

void task_init(void)
{
    struct task *t = kmalloc(sizeof(*t));
    if (!t)
        panic("task_init: out of memory.");

    t->id        = next_id++;
    t->name      = "kernel (idle)";
    t->state     = TASK_RUNNING;
    t->esp       = 0;       /* filled in the first time it is paused */
    t->stack     = 0;       /* it already has a stack: the one from boot.asm */
    t->entry     = 0;
    t->wake_tick = 0;
    t->switches  = 1;
    t->next      = t;       /* a circle of one */

    alive = 1;
    current = t;            /* set last: this is what "tasking is on" means */
}

struct task *task_create(const char *name, void (*entry)(void))
{
    uint32_t flags = irq_save();        /* the heap and the list are shared */

    struct task *t = kmalloc(sizeof(*t));
    uint8_t *stack = kmalloc(TASK_STACK_SIZE);
    if (!t || !stack)
        panic("task_create: out of memory for task '%s'.", name);

    /*
     * Build a fake "paused" stack, so the first switch_context to this
     * task finds what it expects. A stack grows downwards, so we start at
     * the top and push. switch_context will pop four registers and then
     * "ret", which jumps to task_trampoline.
     */
    uint32_t *sp = (uint32_t *)(stack + TASK_STACK_SIZE);
    *--sp = 0;                          /* fake return address for the trampoline
                                           (never used: it never returns) */
    *--sp = (uint32_t)task_trampoline;  /* where "ret" will jump */
    *--sp = 0;                          /* ebp */
    *--sp = 0;                          /* ebx */
    *--sp = 0;                          /* esi */
    *--sp = 0;                          /* edi */

    t->id        = next_id++;
    t->name      = name;
    t->state     = TASK_READY;
    t->esp       = (uint32_t)sp;
    t->stack     = stack;
    t->entry     = entry;
    t->wake_tick = 0;
    t->switches  = 0;

    /* Slot it into the circle, right after the current task. */
    t->next = current->next;
    current->next = t;
    alive++;

    irq_restore(flags);
    return t;
}

void task_yield(void)
{
    uint32_t flags = irq_save();
    schedule();
    irq_restore(flags);
}

void task_sleep(uint32_t ms)
{
    uint32_t hz = timer_hz();
    uint32_t wait = (ms * hz + 999) / 1000;     /* ms -> ticks, rounded up */
    if (wait == 0)
        wait = 1;

    uint32_t flags = irq_save();
    if (current->id == 0)
        panic("task_sleep: task 0 (idle) must never sleep.");
    current->wake_tick = timer_ticks() + wait;
    current->state = TASK_SLEEPING;
    schedule();                 /* returns after the timer woke us */
    irq_restore(flags);
}

void task_exit(void)
{
    __asm__ volatile ("cli");
    if (current->id == 0)
        panic("task_exit: task 0 (idle) must never exit.");

    current->state = TASK_DEAD;
    alive--;
    schedule();                 /* switches away and never comes back */

    panic("task_exit: a dead task was given the CPU.");
    for (;;)
        ;
}

void task_tick(void)
{
    if (!current)
        return;                 /* tasking not started yet */

    /* Wake every sleeper whose time has come. */
    uint32_t now = timer_ticks();
    struct task *t = current;
    do {
        /* The subtraction, read as a signed number, stays correct even
         * when the tick counter wraps round after 497 days. */
        if (t->state == TASK_SLEEPING && (int32_t)(now - t->wake_tick) >= 0)
            t->state = TASK_READY;
        t = t->next;
    } while (t != current);

    /* Preemption: the running task's turn is over, like it or not. */
    schedule();
}

void task_reap(void)
{
    uint32_t flags = irq_save();

    /* Walk the circle once, unhooking and freeing dead tasks. "current"
     * is never dead here (a dead task never gets the CPU again), so we
     * never free the stack we are standing on. */
    struct task *prev = current;
    struct task *t = current->next;
    while (t != current) {
        if (t->state == TASK_DEAD) {
            prev->next = t->next;
            kfree(t->stack);
            kfree(t);
            t = prev->next;
        } else {
            prev = t;
            t = t->next;
        }
    }

    irq_restore(flags);
}

struct task *task_current(void)
{
    return current;
}

uint32_t task_count(void)
{
    return alive;
}

void task_list(void)
{
    static const char *const state_names[] = {
        "ready", "running", "sleeping", "dead",
    };

    uint32_t flags = irq_save();
    kprintf("Tasks:\n");
    struct task *t = current;
    do {
        kprintf("  id %u  %s  turns=%u  %s\n",
                t->id, state_names[t->state], t->switches, t->name);
        t = t->next;
    } while (t != current);
    irq_restore(flags);
}
