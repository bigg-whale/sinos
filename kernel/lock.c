/*
 * lock.c: the mutex (see include/lock.h for the picture and the rules).
 *
 * We run on ONE CPU, so the only thing that can interrupt us is the timer
 * switching to another task. If we switch interrupts off for the few
 * instructions "look at the key, take the key", nobody can sneak in between
 * the look and the take.
 */

#include "lock.h"
#include "task.h"

void mutex_lock(struct mutex *m)
{
    for (;;) {
        /*
         * Remember whether interrupts were on (the EFLAGS register holds
         * that), then switch them off. We restore the old state afterwards
         * instead of always turning them on: this may be called early in
         * boot, before interrupts were switched on for the first time, and
         * a bare "sti" there would switch them on too early.
         */
        uint32_t flags;
        __asm__ volatile ("pushf; pop %0; cli" : "=r"(flags) : : "memory");

        if (!m->locked) {
            m->locked = 1;
            m->owner  = task_current();
            __asm__ volatile ("push %0; popf" : : "r"(flags) : "memory", "cc");
            return;
        }

        /* The key is taken. Put interrupts back, let someone else run, and
         * look again later. */
        __asm__ volatile ("push %0; popf" : : "r"(flags) : "memory", "cc");
        task_yield();
    }
}

void mutex_unlock(struct mutex *m)
{
    /* Plain stores are enough on one CPU: nothing can run "in the middle"
     * of a single store. */
    m->owner  = 0;
    m->locked = 0;
}
