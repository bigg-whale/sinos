/*
 * elf.h: the program loader.
 *
 * A program file is not just code. It starts with a header (the "ELF
 * header") that says what kind of file it is and where to start, and a
 * small table (the "program headers") that says which bytes of the file
 * go where in memory. Loading = reading that plan, building a fresh
 * address space, copying each piece to its place, and starting a task
 * there in ring 3.
 *
 * Real-world picture: a flat-pack furniture kit. The instruction sheet
 * (header) says which pieces go where; the loader assembles the piece of
 * furniture before anyone sits on it.
 */

#ifndef SINOS_ELF_H
#define SINOS_ELF_H

/*
 * Load the ELF program at path (for example "/bin/hello") into its own
 * address space and start it as a new ring-3 task.
 * Returns the new task's id (more than 0), or -1 if the file is missing
 * or is not a program SinOS can run. The reason is printed.
 */
int elf_spawn(const char *path);

#endif
