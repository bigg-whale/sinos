/*
 * task.h: tasks and the scheduler (multitasking).
 *
 * A task is one thing the kernel is running: a function with its own
 * stack. The scheduler gives each ready task a short turn on the CPU, one
 * after another (round robin). The timer forces the switch every tick
 * (10 ms), so no task can keep the CPU to itself. That forcing is called
 * preemption.
 */

#ifndef SINOS_TASK_H
#define SINOS_TASK_H

#include <stdint.h>

/* How big each task's own stack is. */
#define TASK_STACK_SIZE 8192

enum task_state {
    TASK_READY,     /* waiting for its turn */
    TASK_RUNNING,   /* on the CPU right now (only ever one task) */
    TASK_SLEEPING,  /* waiting for a point in time, skipped until then */
    TASK_DEAD,      /* finished; its memory is waiting to be cleaned up */
};

struct task {
    uint32_t         id;         /* task number: 0, 1, 2, ... */
    const char      *name;       /* for humans, shown by task_list() */
    enum task_state  state;
    uint32_t         esp;        /* saved stack pointer while paused. The
                                    rest of the saved registers live ON
                                    that stack. */
    uint8_t         *stack;      /* bottom of its stack (from kmalloc), or
                                    0 for task 0, which uses the boot stack */
    void           (*entry)(void); /* the function this task runs */
    uint32_t         wake_tick;  /* if sleeping: the tick to wake up at */
    uint32_t         switches;   /* how many turns on the CPU it has had */
    void           (*user_entry)(void); /* ring-3 tasks only: where the
                                    program starts. 0 for kernel tasks. */
    uint32_t         user_stack; /* ring-3 tasks only: virtual address of
                                    the page that is the program's own
                                    stack. 0 for kernel tasks. */
    uint32_t         user_esp;   /* ring-3 tasks only: the stack pointer the
                                    program starts with. */
    uint32_t         page_dir;   /* Milestone 8: the physical address of
                                    this task's OWN page directory, or 0
                                    for "use the kernel's directory". */
    char             name_buf[24]; /* a copy of the name, for programs
                                    loaded from files (name points here) */
    struct task     *next;       /* next task in the circle */
};

/* Turn the code that is running right now (kernel_main) into task 0.
 * Needs the heap. Call before the timer starts. */
void task_init(void);

/* Make a new task that will run entry(). It starts on a later tick.
 * When entry() returns, the task ends by itself. */
struct task *task_create(const char *name, void (*entry)(void));

/*
 * Make a new task that runs entry() in RING 3 (user mode). It gets two
 * stacks: its own user stack (one page, used while the program runs) and
 * a kernel stack (used only while the kernel works for it: interrupts
 * and system calls). The program must end with the exit system call.
 */
struct task *task_create_user(const char *name, void (*entry)(void));

/*
 * Milestone 8: make a ring-3 task for a program loaded from a file. It
 * runs in its own address space "page_dir" (from paging_new_dir), starts
 * at "entry" with its stack pointer at "user_esp". The name is copied.
 * When the task is cleaned up, the whole address space is freed too.
 * Returns 0 if out of memory.
 */
struct task *task_create_process(const char *name, uint32_t entry,
                                 uint32_t user_esp, uint32_t page_dir);

/* Is there a task with this id that has not finished? 1 = yes. */
int task_alive(uint32_t id);

/* Give up the rest of this turn (cooperative: "after you"). */
void task_yield(void);

/* Sleep for at least ms milliseconds. Other tasks run meanwhile. */
void task_sleep(uint32_t ms);

/* End the current task. Never returns. */
void task_exit(void) __attribute__((noreturn));

/* Called by the timer on every tick: wake sleepers, then switch task. */
void task_tick(void);

/* Free the memory of finished tasks. Called by task 0 when it is idle. */
void task_reap(void);

/* The task on the CPU right now, and how many tasks exist (not dead). */
struct task *task_current(void);
uint32_t task_count(void);

/* Print a table of all tasks (a tiny "ps"). */
void task_list(void);

#endif
