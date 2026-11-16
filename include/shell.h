/*
 * shell.h: the command line (the shell).
 *
 * A shell is the program that waits for you to type a command, runs it,
 * and shows the answer. Like a waiter: you say what you want, it goes and
 * gets it, then it comes back and waits for the next order.
 */

#ifndef SINOS_SHELL_H
#define SINOS_SHELL_H

/* The shell's task function. Make a kernel task from it with
 * task_create("shell", shell_main). It never returns. */
void shell_main(void);

/* One typed character from the keyboard or the serial port, or -1 if
 * nothing is waiting. Never waits. The game uses it too. */
int shell_poll_char(void);

#endif
