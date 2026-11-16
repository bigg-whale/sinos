/*
 * lock.h: a simple lock (a "mutex") so that only one task at a time can use
 * something shared.
 *
 * Real-world picture: a cafe with ONE bathroom and ONE key on a hook. To go
 * in, you take the key. If the hook is empty, someone is inside, so you wait
 * (here: you let other tasks run and try again a moment later). When you come
 * out, you hang the key back. Nobody can ever walk in on somebody else.
 *
 * Why SinOS needs it: the FAT16 code uses shared sector buffers, and the ATA
 * disk driver polls the disk with no way to be interrupted half-way. The
 * timer can switch tasks (preemption) at ANY moment. Without the key, task A
 * could be halfway through a disk operation when the switch happens, and
 * task B would then scribble over the same buffers.
 *
 * Rules:
 *   - Always unlock what you locked, on every path out of your code.
 *   - Do not lock a mutex you already hold (no nesting): you would wait for
 *     yourself forever.
 *   - This is for ordinary tasks. It waits by yielding, so never take it
 *     inside an interrupt handler.
 */

#ifndef SINOS_LOCK_H
#define SINOS_LOCK_H

struct task;   /* defined in task.h; we only keep a pointer to one */

struct mutex {
    volatile int  locked;   /* 1 = the key is taken, 0 = the key is on the hook */
    struct task  *owner;    /* who holds the key (for debugging), 0 if nobody */
};

/* A mutex that starts out free. Use: static struct mutex m = MUTEX_INIT; */
#define MUTEX_INIT {0, 0}

/* Take the key. Waits (letting other tasks run) until it is free. */
void mutex_lock(struct mutex *m);

/* Hang the key back. */
void mutex_unlock(struct mutex *m);

#endif
