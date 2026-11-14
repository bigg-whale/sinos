# Milestone 5: Multitasking (Nov 14, 2026)

## What we did

SinOS can now run several things "at the same time". We built **tasks**: small jobs that each have their own stack. We built a **scheduler** that decides whose turn it is. We built the **context switch**, about 20 lines of assembly that moves the CPU from one task to another. The timer forces a switch every 10 ms, so no task can keep the CPU to itself.

This note is longer than the others on purpose. The milestone was built without a live explanation, so everything you need is written down here. Read it slowly, one section at a time.

## The big idea: one CPU runs one thing at a time

A CPU core can only run **one** instruction stream at any moment. So how do 50 apps run "at once" on your laptop? They don't. The kernel switches between them so fast that it looks like they all run together. This is **multitasking**.

Real-world picture: **a chess master playing 20 boards**. She makes one move, remembers the position on that board, and walks to the next board. Each opponent feels like they have her full attention. In truth she plays one move at a time, and everyone else waits.

| Chess master | SinOS |
| --- | --- |
| the master herself | the one CPU core |
| a board with a game on it | a **task** |
| the position on a board | the task's saved registers and its own stack |
| remembering the position before leaving | saving the registers (the push instructions in `switch.asm`) |
| walking to the next board | the **context switch** |
| deciding which board is next | the **scheduler** |
| a bell that rings every 10 ms: "time is up, move on" | the **timer tick** (IRQ 0, 100 times a second) |
| a player who says "I'm thinking, don't move on" (and is ignored) | a task that never gives up the CPU, but gets switched out anyway (**preemption**) |
| a board whose player went for coffee for 500 ms | a **sleeping** task |

## What a task is

A **task** is one thing the kernel is running: a function with its own stack. Each task has a record that describes it. In C it is `struct task` in `include/task.h`.

| Field | What it is | Picture |
| --- | --- | --- |
| `id` | the task number: 0, 1, 2, ... | the number painted on the board |
| `name` | text for humans, shown by `task_list()` | a label: "letter A" |
| `state` | one of four states (see below) | is the player here, away, or gone |
| `esp` | the saved stack pointer while the task is paused. The other saved registers live **on that stack**. | a bookmark that says where the paused game lies |
| `stack` | the address of the task's stack memory (from `kmalloc`), or 0 for task 0 | the table the board stands on |
| `entry` | the function the task runs | the opening move of this game |
| `wake_tick` | if sleeping: the tick number to wake up at | the time on the coffee break |
| `switches` | how many turns on the CPU the task has had (the `turns=` column) | a counter of visits |
| `next` | the next task in the circle | the next board along the row |

### Why every task needs its OWN stack

A **stack** holds a function's local variables and the return addresses of the functions that called it. Picture: **a pile of sticky notes** that grows with each call and shrinks with each return.

Now imagine two tasks that share one pile. Task A calls a function and puts a note on the pile. The timer switches to task B, which puts its own notes on top. When A comes back, its notes are buried under B's. They are mixed up and in the wrong order. Everything breaks.

So each task gets its own pile. `TASK_STACK_SIZE` is **8192 bytes** (8 KiB), taken from the heap with `kmalloc`. Task 0 is the exception: it keeps the stack that `boot.asm` set up, so its `stack` field is 0.

### The four states

| State | Meaning | Picture |
| --- | --- | --- |
| `TASK_READY` | waiting for its turn | player sitting at the board, waiting |
| `TASK_RUNNING` | on the CPU right now. Only ever **one** task. | the master is at this board |
| `TASK_SLEEPING` | waiting for a time to pass. The scheduler skips it. | player gone for coffee |
| `TASK_DEAD` | finished. Its memory waits to be cleaned up. | game over, board waiting to be cleared |

## The context switch (`proc/switch.asm`)

**The problem.** We want to pause task A in the middle of its work and later continue it exactly where it stopped, as if nothing happened.

**The trick.** A task's whole "where was I" lives on **its own stack**: the return addresses and the saved registers. So "which task is running" comes down to one number: where **`esp`** (the stack pointer) points. Swap `esp` to another task's stack, and the CPU is suddenly in the middle of a different task. That is the whole trick.

Real-world picture: **bookmarks in two books**. You don't copy a book. You just move to the other book, which has its own bookmark.

The function is `switch_context(uint32_t *old_esp, uint32_t new_esp)`. Step by step:

1. **Push four registers** onto the old task's stack: `ebp`, `ebx`, `esi`, `edi`.
2. **Read the two arguments** from the stack. `eax` gets `old_esp` (a pointer: where to write the old task's `esp`). `edx` gets `new_esp` (a number: the new task's saved `esp`).
3. **The switch itself, two instructions:**
   - `mov [eax], esp` writes the old task's `esp` into its `struct task`. This is the bookmark.
   - `mov esp, edx` loads the new task's `esp`. From this line on, we are on the **new** task's stack.
4. **Pop four registers** from the new stack: `edi`, `esi`, `ebx`, `ebp`. These are the ones the new task pushed when it was paused.
5. **`ret`** pops the return address from the new stack and jumps there. That is the place where the new task was paused, inside its own call to `switch_context`.

The function "returns" into a different task than the one that called it. That is the magic. Note that the old task's `switch_context` call looks like it never ends. It does end, much later, when some other task switches back to it.

### Why only four registers?

The C rules for calling functions (the **calling convention**) say:

- `eax`, `ecx`, `edx` may be **destroyed** by any function call. The C compiler already assumes they are gone after a call, so it never keeps anything important in them across a call.
- `ebx`, `esi`, `edi`, `ebp` must **survive** a call. A function that uses them must put them back.

`switch_context` is called like a normal function from C (from `schedule()`). So the compiler has already saved whatever it cares about in `eax`, `ecx`, `edx`. We only need to keep the four that must survive. (`esp` is handled by the swap itself, and `eip` is the return address.)

### A task preempted by the timer: everything is already saved

When the **timer** pauses a task, the CPU was in the middle of any instruction, with any value in any register, not at a neat function call. Here `isr_common` in `isr.asm` already saved **all** registers (`pusha`, plus the four segment registers) on that task's own stack, and the CPU pushed `eflags`, `cs` and `eip`. So the paused task's stack looks like this (top is lower down in memory, shown first):

```
   esp saved in struct task points here
        |
        v
   +-----------------------------+
   | edi, esi, ebx, ebp          |  <- pushed by switch_context
   +-----------------------------+
   | return address into         |  <- where schedule() continues
   | schedule()                  |
   +-----------------------------+
   | ... C stack frames of       |  <- schedule, task_tick, timer_handler,
   | the calls on the way in ... |     irq_dispatch, isr_handler
   +-----------------------------+
   | gs fs es ds                 |  <- pushed by isr_common
   | eax ecx edx ebx esp ebp     |
   | esi edi  (from pusha)       |
   | interrupt number, err code  |
   +-----------------------------+
   | eip, cs, eflags             |  <- pushed by the CPU itself
   +-----------------------------+
   | the task's own stack frames |  <- what the task was doing
   | (its local variables, ...)  |
   +-----------------------------+
```

So the four registers saved in `switch_context` are only what the C code of the **switch path** needs. The task's real state, all its registers, sits lower down, saved by `isr_common`. When the task gets its turn again, the pops in `switch_context` return it through all those C frames, then `isr_common` pops everything back and `iret` resumes the task at the exact instruction where the timer cut it off.

## How a brand new task starts

A new task has never run, so nobody ever paused it. There is no saved state. But the first `switch_context` to it will still do "pop four registers, then `ret`". So `task_create` **builds a fake paused stack** that looks like the task was paused a moment ago.

A stack grows downwards, so the code starts at the top of the memory block and pushes (from first to last):

```
   top of the 8192 bytes
   +-------------------------+
   | 0 (fake return address) |  never used: the trampoline never returns
   +-------------------------+
   | address of              |  <- the "ret" will jump here
   | task_trampoline         |
   +-------------------------+
   | 0  (ebp)                |
   | 0  (ebx)                |
   | 0  (esi)                |
   | 0  (edi)                |  <- esp saved in struct task points here
   +-------------------------+
```

On the first switch to this task, `switch_context` pops `edi`, `esi`, `ebx`, `ebp` (all zeros, harmless) and then `ret` takes the next value, the address of `task_trampoline`, and jumps into it.

### The trampoline, and why it must run `sti`

**`task_trampoline`** is the first code every new task runs. It does three things:

1. `sti`: switch interrupts back on.
2. `current->entry()`: run the task's real function.
3. `task_exit()`: when the function returns, end the task.

**Why `sti`?** The first switch to a new task happens **inside the timer interrupt**, where the CPU keeps interrupts switched off (the IDT uses "interrupt gates"). A normal paused task gets interrupts back when `iret` restores its old `eflags`. A new task has no interrupted code and no `iret`. So nobody would ever switch interrupts on again. The timer would never fire, and this task would run forever. The `sti` fixes that by hand.

A trampoline is a small piece of code whose only job is to bounce you into the right place. Here it also guarantees that a task function that simply returns will end the task cleanly.

## The scheduler (`schedule()` in `task.c`)

The **scheduler** answers "who goes next?". Ours is **round robin**: everyone gets a turn, in order, one after another, round and round. Picture: **a queue at a bakery where, after you are served, you go to the back**.

- All tasks sit in a **circular linked list**. Each task's `next` points to the next one, and the last points back to the first.
- `schedule()` starts at the task after the current one and walks round the circle until it finds a `TASK_READY` task.
- If it comes all the way back to the current task and that one is still running, it just keeps running.
- If it finds one, it marks the old task `READY` (if it was running), marks the new one `RUNNING`, adds 1 to its `switches`, and calls `switch_context`.

**Task 0 is the idle task.** It is `kernel_main` itself, turned into a task by `task_init()`. It ends in a loop of `task_reap()` and `hlt`. It is never asleep and never dies. So there is **always at least one ready task**, and the scheduler can never get stuck. If it ever did, it panics.

`hlt` puts the CPU to sleep until the next interrupt. That saves power compared to spinning in an empty loop. Picture: **a night guard who dozes until the doorbell rings**. When the bell rings (the timer), he wakes, the handler runs, other tasks get their turns, and when nothing else wants the CPU he dozes off again.

New tasks are inserted into the circle **right after the current task**. This matters for the log output below.

## Preemption: the timer takes the CPU away

**Preemptive** multitasking means the kernel takes the CPU away by force, using the timer. **Cooperative** multitasking means each task must politely give the CPU up itself.

Picture: **a meeting with a speaker**. Cooperative: the speaker stops when he feels like it, and if he never does, nobody else ever talks. Preemptive: a moderator with a bell says "time" every 10 ms, whether the speaker is finished or not.

SinOS is preemptive. `task_yield()` also exists. It is the cooperative one: a task calls it to say "after you" and give up the rest of its turn. The demo does not need it.

### The path of one forced switch

```
timer chip fires IRQ 0
  -> CPU pushes eflags, cs, eip and jumps to the stub isr32
  -> isr_common         saves ALL registers on the task's own stack
  -> isr_handler        (idt.c)
  -> irq_dispatch       sends the EOI, then calls the handler
  -> timer_handler      (timer.c) counts the tick, draws the uptime
  -> task_tick          wakes sleepers whose time has come
  -> schedule           picks the next READY task
  -> switch_context     swaps esp: now we are on the other task's stack
```

The old task is now frozen in the middle of `switch_context`, on its own stack. Later, some other tick makes `schedule()` pick it again. `switch_context` swaps `esp` back, pops the four registers and `ret`s into `schedule`, which returns through `task_tick`, `timer_handler`, `irq_dispatch` and `isr_handler` into `isr_common`. There `pop gs/fs/es/ds`, `popa` and `iret` restore everything the CPU had and resume the task at the exact instruction where the timer cut in. The task never noticed.

That is why `task_tick()` must be the **last** thing `timer_handler` does. It may not "return" until much later, when this task gets another turn.

## Sleeping

`task_sleep(ms)` puts the current task to sleep for at least `ms` milliseconds:

1. Turn milliseconds into ticks (`ms * hz / 1000`, rounded up, at least 1). `timer_hz()` tells us the rate. We added it for this.
2. Write `wake_tick = now + ticks` and set the state to `TASK_SLEEPING`.
3. Call `schedule()`, which skips this task from now on.

On every tick, `task_tick` walks the circle. Any sleeper whose time has come becomes `READY` again. The time check uses a signed subtraction, so it stays correct even when the tick counter wraps round (after about 497 days).

**Why a sleeping task uses no CPU.** A sleeping task is not in the running at all. The scheduler passes over it, so it never gets a turn until its wake tick. Compare **busy waiting**, which is what `busy_wait_ticks` does: the task sits in a loop and keeps asking "is it time yet?", using up its whole turn doing nothing useful.

Picture: **waiting for a parcel**. Busy waiting is standing at the door staring at the street. Sleeping is going to bed and setting an alarm. The counter task in the demo sleeps. Task A and B busy-wait on purpose, to prove preemption.

Task 0 must never sleep, because then nothing might be ready. The code panics if it tries.

## Ending a task

When a task function returns, `task_trampoline` calls `task_exit()`:

1. `cli`: interrupts off.
2. State becomes `TASK_DEAD`, and the count of living tasks goes down.
3. `schedule()` switches away. It never comes back.

**Why doesn't `task_exit` free its own memory?** Because a task **cannot free the stack it is standing on**. While `task_exit` runs, the CPU is using that very stack (every local variable and return address is on it). If we freed it now, the next call would write onto memory the heap may hand to someone else. Picture: **sawing off the branch you are sitting on**.

So the dead task stays in the circle, marked `DEAD`. The scheduler skips it. Later the idle task calls **`task_reap()`** in its loop. This runs on task 0's own stack, so it is safe. `task_reap` walks the circle once, unhooks each dead task from the list, and `kfree`s its stack and its struct. The current task is never dead, so it never frees the stack it stands on.

## Two things that had to change because of multitasking

### (a) The EOI is now sent before the handler (`idt.c`)

The **EOI** (end of interrupt) is the message to the PIC: "done, you may send the next one". Before, `irq_dispatch` called the handler first and sent the EOI after.

Now the timer handler may switch to another task, and the code after the handler does not run until the old task gets the CPU back. That could be many ticks later. With a late EOI, the PIC would think we are still busy and would send **no more timer ticks** meanwhile. The timer would freeze, and so would multitasking.

So the EOI goes **first**. This is safe because interrupts stay switched off until the handler is finished (the IDT entries are "interrupt gates"), so no new interrupt can pile up on this one.

### (b) "Do not disturb": `irq_save` and `irq_restore`

Now any code can be cut off by the timer at any point, and the next task may then run the same kind of code. Two tasks can mess each other up.

Examples:

- **`kprintf`.** Task A prints "Hello", the timer switches to B in the middle, B prints its line, and the screen shows the two lines mixed together.
- **The task list.** `task_create` is halfway through adding a task to the circle when the timer fires and `schedule` walks a half-changed list.

The fix is a "do not disturb" sign:

- `irq_save()` saves the CPU flags and switches interrupts **off** (`cli`). It returns the old flags.
- `irq_restore(flags)` puts the flags back. If interrupts were already off before, they stay off. That means the pair is safe to nest.

`kprintf` (in `lib/printf.c`) now wraps its whole body in this pair. So do `task_create`, `task_yield`, `task_sleep`, `task_reap` and `task_list`.

**A known limitation (honest note).** `kmalloc` and `kfree` themselves are **not** protected. The calls inside `task.c` are covered, because those functions switch interrupts off around them. But if a task calls `kmalloc` or `kfree` directly, the timer could switch tasks in the middle of the heap code, and two tasks could damage the heap's chain of blocks. A task that allocates memory would need the same `irq_save` and `irq_restore` around it. The demo tasks never call `kmalloc`, so it cannot bite here. It is a thing to fix before real programs run.

## Why 10 ms? (What if we switched a million times a second?)

Every switch **costs time**. The CPU has to enter the interrupt, save the registers, run the scheduler, swap stacks and restore. It also makes the CPU's helper memory (caches) less useful, because the new task uses different data.

At 100 switches a second, that cost is a tiny fraction of the time, and humans feel nothing. At a million switches a second, each task gets 1 microsecond per turn. The switch itself takes about as long as that, so **almost all the time would go on switching and almost none on real work**. The computer would be busy but doing nothing. (Picture: the chess master spends all her time walking between boards and never makes a move.)

So there is a balance: short enough that everything feels live, long enough that the switching cost stays small. 10 ms is a common, sensible choice.

## Files added

- `proc/switch.asm`: the context switch (the swapping of bookmarks).
- `proc/task.c`: tasks, the scheduler, sleep, exit and reap.
- `include/task.h`: `struct task`, the four states and the function list.

## Files changed

- `kernel/kernel.c`: the three demo tasks (letter A, letter B, counter), creating them, and the idle loop with `task_reap()` and `hlt`.
- `kernel/timer.c`: `timer_handler` now ends with `task_tick()`.
- `include/timer.h`: new `timer_hz()`, so `task_sleep` can turn milliseconds into ticks.
- `kernel/idt.c`: the EOI is now sent before the IRQ handler.
- `include/io.h`: new `irq_save()` and `irq_restore()`.
- `lib/printf.c`: `kprintf` switches interrupts off while it prints.
- `Makefile`: the new files, and `make log` now runs for **9 seconds** instead of 6, so the whole demo fits in the log.

## How we know it works

All of these numbers come from the real serial log.

```
Multitasking ready: 4 tasks.
Tasks:
  id 0  running  turns=1  kernel (idle)
  id 3  ready  turns=0  counter
  id 2  ready  turns=0  letter B
  id 1  ready  turns=0  letter A
Interrupts switched on. The tasks start now.
BABABABA[count 1]BABABABATimer: 1 second of uptime (100 ticks)
[count 2]BABABABA[count 3]BABABABATimer: 2 seconds of uptime (200 ticks)
[count 4]BABABABA[count 5]
All three tasks finished. Heap in use: 40 bytes.
Tasks:
  id 0  running  turns=83  kernel (idle)
```

**What each part shows:**

- **A and B interleave, and each prints 20 letters.** Neither task ever gives up the CPU: each one busy-waits 10 ticks (100 ms) before every letter. If the kernel only switched when a task asked, A would print all 20 letters and only then B would start. The letters alternate, so the timer must be taking the CPU away by force. That **proves preemption**.
- **B comes before A.** Each new task is inserted right after task 0 in the circle. So the last one created is the first one after task 0, and the newest runs first. The list at the top shows the same order: 0, 3, 2, 1. The circle is walked in that order, so the counter is first, then B, then A.
- **The counter prints every 500 ms.** `[count N]` shows up after every 4 to 5 letters of each of A and B. Each letter takes 100 ms, and the two tasks share the CPU, so the 500 ms of the counter is about 4 to 5 letters each. Between counts the counter sleeps and uses no CPU.
- **The timer line still appears.** `Timer: 1 second of uptime (100 ticks)` is printed from inside the timer handler, right in the middle of other output, and still comes out whole. The `irq_save` in `kprintf` keeps each message in one piece.
- **After all three ended, the list shows only task 0.** The dead tasks were unhooked from the circle by `task_reap`.
- **The heap holds 40 bytes.** That is task 0's own struct: 9 fields of 4 bytes each is **36 bytes**, rounded up to a multiple of 8 gives **40**. So the stacks (8192 bytes each) and the structs of the three dead tasks were all freed.
- **Task 0 had 83 turns.** It gets a turn whenever the others are not taking it, including the times it woke from `hlt`.

**Older things still work:**

- The build gave **0 warnings**.
- Keyboard test after the demo: the keys `h`, `i`, Shift+`h`, Shift+`1`, Space, `x`, Backspace and Enter gave `hiH! x`, then a backspace character, then a new line. So moving the EOI did not break the keyboard.
- `make DIVZERO_TEST=1 log` still ends in `CPU exception 0: Divide error`, and `make PAGEFAULT_TEST=1 log` still shows the page fault at `0xDEAD0000`.
- All the Milestone 4 self-tests (PMM, paging, heap) still print `OK`.

Nothing else was tested. In particular, we did not test `task_yield`, and we did not test tasks that call `kmalloc` directly.

## My own words (check-question answers)

Not answered yet. These are the three check questions for Milestone 5. Read the note first, then answer in your own words.

1. **What exactly gets saved during a context switch, and why?**
   _(Sin to answer)_
2. **Preemptive vs cooperative multitasking: what's the difference?**
   _(Sin to answer)_
3. **What would happen if we switched tasks a million times a second?**
   _(Sin to answer)_
