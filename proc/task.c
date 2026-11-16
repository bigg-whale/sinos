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
#include "pmm.h"
#include "paging.h"
#include "gdt.h"
#include "io.h"
#include "timer.h"
#include "kprintf.h"

/* In switch.asm. */
void switch_context(uint32_t *old_esp, uint32_t new_esp);

/* In usermode.asm: jump down into ring 3. Never returns. */
void enter_user_mode(uint32_t entry, uint32_t user_esp) __attribute__((noreturn));

/*
 * Where user stacks live in virtual memory. Task N gets the page at
 * USER_STACK_BASE + N * 2 pages. The page after it is left unmapped on
 * purpose (a "guard"): a stack that grows too far hits a page fault
 * instead of silently eating the next task's stack.
 */
#define USER_STACK_BASE 0xB0000000u
#define USER_STACK_STEP 0x2000u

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

    /*
     * Tell the CPU which kernel stack belongs to the task we are about to
     * run: "if an interrupt or system call arrives while it is in ring 3,
     * start at the TOP of this stack." The top is right, because while a
     * task runs in ring 3 its kernel stack is empty. Task 0 has no stack
     * of ours and never runs in ring 3, so it is skipped.
     */
    if (next->stack)
        tss_set_kernel_stack((uint32_t)next->stack + TASK_STACK_SIZE);

    /*
     * Milestone 8: switch to the next task's address space. A program
     * loaded from a file has its own page directory; everyone else uses
     * the kernel's. This is safe in the middle of kernel code because the
     * kernel part (our code, this stack, the heap) is the same in every
     * directory.
     */
    paging_switch_dir(next->page_dir ? next->page_dir : paging_kernel_dir());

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
    if (current->user_entry) {
        /* A ring-3 task: drop down into user mode. Interrupts come back
         * on by themselves there (the eflags we hand to iret say so). */
        enter_user_mode((uint32_t)current->user_entry, current->user_esp);
    }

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
    t->user_entry = 0;
    t->user_stack = 0;
    t->user_esp  = 0;
    t->page_dir  = 0;
    t->name_buf[0] = 0;
    t->wake_tick = 0;
    t->switches  = 1;
    t->next      = t;       /* a circle of one */

    alive = 1;
    current = t;            /* set last: this is what "tasking is on" means */
}

/* Shared by task_create and task_create_user. For a kernel task
 * user_entry is 0. */
static struct task *task_new(const char *name, void (*entry)(void),
                             void (*user_entry)(void),
                             uint32_t page_dir, uint32_t user_esp)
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
    t->user_entry = user_entry;
    t->user_stack = 0;
    t->user_esp  = user_esp;
    t->page_dir  = page_dir;
    t->name_buf[0] = 0;
    t->wake_tick = 0;
    t->switches  = 0;

    if (page_dir) {
        /* A program from a file: keep our own copy of its name, because
         * the caller's text (the shell's line) will be overwritten. Its
         * stack is already set up in its own address space. */
        uint32_t i = 0;
        while (name[i] && i < sizeof(t->name_buf) - 1) {
            t->name_buf[i] = name[i];
            i++;
        }
        t->name_buf[i] = 0;
        t->name = t->name_buf;
    } else if (user_entry) {
        /*
         * The program's own stack: one fresh frame of RAM, mapped where
         * ring 3 may read and write it. Wiped first, so the program
         * cannot read whatever was in that frame before.
         */
        uint32_t frame = pmm_alloc_frame();
        if (frame == 0)
            panic("task_create_user: out of memory for task '%s'.", name);
        t->user_stack = USER_STACK_BASE + t->id * USER_STACK_STEP;
        paging_map(t->user_stack, frame, PAGE_WRITE | PAGE_USER);
        uint32_t *page = (uint32_t *)t->user_stack;
        for (int i = 0; i < 1024; i++)
            page[i] = 0;
        t->user_esp = t->user_stack + 4096;     /* stacks grow down */
    }

    /* Slot it into the circle, right after the current task. */
    t->next = current->next;
    current->next = t;
    alive++;

    irq_restore(flags);
    return t;
}

struct task *task_create(const char *name, void (*entry)(void))
{
    return task_new(name, entry, 0, 0, 0);
}

struct task *task_create_user(const char *name, void (*entry)(void))
{
    return task_new(name, 0, entry, 0, 0);
}

struct task *task_create_process(const char *name, uint32_t entry,
                                 uint32_t user_esp, uint32_t page_dir)
{
    if (!page_dir || !entry)
        return 0;
    return task_new(name, 0, (void (*)(void))entry, page_dir, user_esp);
}

int task_alive(uint32_t id)
{
    uint32_t flags = irq_save();
    int found = 0;
    struct task *t = current;
    do {
        if (t->id == id && t->state != TASK_DEAD)
            found = 1;
        t = t->next;
    } while (t != current && !found);
    irq_restore(flags);
    return found;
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
    /* ms -> ticks, rounded up. Whole seconds and the leftover are done
     * apart, because "ms * hz" would overflow for a sleep of 12 hours or
     * more (a program may ask for any number) and wake it far too early. */
    uint32_t wait = (ms / 1000) * hz + ((ms % 1000) * hz + 999) / 1000;
    if (wait == 0)
        wait = 1;
    if (wait > 0x7FFFFFFFu)     /* task_tick compares as a signed number */
        wait = 0x7FFFFFFFu;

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
            if (t->user_stack) {
                /* Give the user stack's frame back and remove its page. */
                uint32_t frame = paging_get_phys(t->user_stack);
                paging_unmap(t->user_stack);
                pmm_free_frame(frame);
            }
            if (t->page_dir) {
                /* A program from a file: give back its whole address
                 * space (code, data, stack, page tables, directory).
                 * We run as task 0 here, on the kernel's directory, so
                 * that directory is not the one in CR3. */
                paging_free_dir(t->page_dir);
            }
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
        kprintf("  id %u  %s  %s  turns=%u  %s\n",
                t->id,
                t->page_dir ? "ring 3, own memory" : t->user_entry ? "ring 3" : "ring 0",
                state_names[t->state], t->switches, t->name);
        t = t->next;
    } while (t != current);
    irq_restore(flags);
}
