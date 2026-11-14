/*
 * timer.h: the PIT (Programmable Interval Timer), SinOS's clock.
 *
 * The timer makes IRQ 0 fire at a steady rate. Each firing is one "tick".
 * Counting ticks gives the kernel a sense of time: how long it has been
 * running, and (later) when to switch from one task to another.
 */

#ifndef SINOS_TIMER_H
#define SINOS_TIMER_H

#include <stdint.h>

/* Start the timer so that it ticks hz times per second (for example 100). */
void timer_init(uint32_t hz);

/* How many ticks have happened since timer_init(). */
uint32_t timer_ticks(void);

/* How many ticks make one second (the hz given to timer_init()). */
uint32_t timer_hz(void);

/* How many whole seconds have passed since timer_init(). */
uint32_t timer_uptime_seconds(void);

#endif
