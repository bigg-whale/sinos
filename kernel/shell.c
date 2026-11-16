/*
 * shell.c: the SinOS shell.
 *
 * What it does, in a loop forever:
 *   1. print the prompt "sinos> "
 *   2. read one line of typing (from the keyboard or the serial port)
 *   3. cut the line into words
 *   4. run the command named by the first word
 *
 * It runs as an ordinary kernel task (ring 0), so it is scheduled like any
 * other task. While it waits for you to type, it sleeps in short naps so
 * the CPU can rest and other tasks can run. Like a waiter who checks your
 * table every few seconds instead of standing there staring at you.
 */

#include <stdint.h>
#include "shell.h"
#include "keyboard.h"
#include "serial.h"
#include "kprintf.h"
#include "string.h"
#include "task.h"
#include "vga.h"
#include "vfs.h"
#include "pmm.h"
#include "heap.h"
#include "timer.h"
#include "elf.h"
#include "game.h"

#define LINE_MAX  128   /* longest line we accept (counting the ending 0) */
#define MAX_WORDS (LINE_MAX / 2)  /* a 127-char line can never hold more words */
#define NAME_MAX  32    /* longest program name for "run" */

/* ---------- reading a line ---------- */

/* Get one typed character from the keyboard or serial port, or -1. */
static int poll_char(void)
{
    int c = keyboard_getchar();
    if (c < 0)
        c = serial_getchar();
    return c;
}

int shell_poll_char(void)
{
    return poll_char();
}

/*
 * Read one line into buf. Characters appear on screen as you type them
 * (the keyboard driver does not echo, so we do it here). Backspace erases
 * the last typed char. Enter ends the line.
 */
static void read_line(char *buf)
{
    int len = 0;

    for (;;) {
        int c = poll_char();
        if (c < 0) {
            task_sleep(10);          /* nothing typed: nap, do not burn the CPU */
            continue;
        }

        if (c == '\r' || c == '\n') {            /* Enter */
            kprintf("\n");
            buf[len] = 0;
            return;
        }
        if (c == '\b' || c == 0x7F) {            /* Backspace */
            if (len > 0) {
                len--;
                kprintf("\b \b");    /* step back, blank the char, step back */
            }
            continue;
        }
        if (c < 32 || c >= 0x80)     /* control chars and arrow codes: ignore */
            continue;
        if (len >= LINE_MAX - 1)     /* line is full: ignore extra chars */
            continue;

        buf[len++] = (char)c;
        kprintf("%c", c);
    }
}

/*
 * Cut the line into words, in place: every run of spaces becomes a 0 byte,
 * and argv[] points at the start of each word. "echo hi  you" turns into
 * "echo\0hi\0\0you" with three pointers. Returns how many words. MAX_WORDS
 * is big enough for the wordiest line that fits in LINE_MAX ("a a a ..."),
 * so no word is ever lost or glued to its neighbour.
 */
static int split_words(char *line, char *argv[])
{
    int argc = 0;
    char *p = line;

    while (*p && argc < MAX_WORDS) {
        while (*p == ' ')
            *p++ = 0;
        if (*p == 0)
            break;
        argv[argc++] = p;
        while (*p && *p != ' ')
            p++;
    }
    return argc;
}

/* ---------- the commands ---------- */

static void cmd_help(void)
{
    kprintf("Commands:\n");
    kprintf("  help         show this list\n");
    kprintf("  clear        clear the screen\n");
    kprintf("  echo <text>  print the text\n");
    kprintf("  ls [path]    list a folder (default /)\n");
    kprintf("  cat <path>   show the contents of a file\n");
    kprintf("  write <file> <text>   create or replace a file (under /disk)\n");
    kprintf("  append <file> <text>  add text to the end of a file (under /disk)\n");
    kprintf("  rm <file>    delete a file (under /disk)\n");
    kprintf("  ps           list the tasks\n");
    kprintf("  mem          show memory use\n");
    kprintf("  uptime       show how long SinOS has been running\n");
    kprintf("  run <name>   start the program /bin/<name> and wait for it\n");
    kprintf("  game         play Sin Snake (arrows/WASD, P pause, Q quit)\n");
}

static void cmd_echo(int argc, char *argv[])
{
    for (int i = 1; i < argc; i++) {
        if (i > 1)
            kprintf(" ");
        kprintf("%s", argv[i]);
    }
    kprintf("\n");
}

/*
 * ls: ask the VFS for entry 0, 1, 2, ... of the folder until it says
 * stop. vfs_readdir returns -1 both at the end of the folder AND when the
 * path is not a folder, so we use vfs_stat first to tell the two apart.
 */
static void cmd_ls(int argc, char *argv[])
{
    const char *path = (argc > 1) ? argv[1] : "/";
    struct vfs_stat st;

    if (vfs_stat(path, &st) != 0) {
        kprintf("ls: %s: no such file or folder\n", path);
        return;
    }
    if (!st.is_dir) {
        kprintf("ls: %s: not a folder\n", path);
        return;
    }

    char name[VFS_MAX_PATH];
    for (uint32_t i = 0; vfs_readdir(path, i, name, &st) == 0; i++)
        kprintf("%s %u %s\n", st.is_dir ? "dir " : "file", st.size, name);
}

static void cmd_cat(int argc, char *argv[])
{
    if (argc < 2) {
        kprintf("cat: missing file name\n");
        return;
    }

    int fd = vfs_open(argv[1]);
    if (fd < 0) {
        kprintf("cat: cannot open %s\n", argv[1]);
        return;
    }

    /* Read in small chunks and print byte by byte. A file need not be
     * text (try "cat /bin/hello"): a 0 byte must not cut the output short,
     * and control bytes must not move the cursor about, so anything that
     * is not a printable character, a newline or a tab is shown as '.'. */
    char chunk[64];
    int n;
    while ((n = vfs_read(fd, chunk, sizeof chunk)) > 0) {
        for (int i = 0; i < n; i++) {
            unsigned char c = (unsigned char)chunk[i];
            if ((c >= 32 && c < 127) || c == '\n' || c == '\t')
                kprintf("%c", c);
            else if (c != '\r')
                kprintf(".");
        }
    }
    vfs_close(fd);
    if (n < 0)
        kprintf("cat: %s: %s\n", argv[1], vfs_strerror(n));
}

/*
 * write and append share this code. The text is the remaining words joined
 * by single spaces, with a newline at the end ("write a.txt hi  you" saves
 * "hi you\n"). The words were cut out of a line of at most LINE_MAX
 * characters, so the buffer below always has room; the checks are there
 * anyway so it can never overflow. */
static void cmd_write(int argc, char *argv[], int append)
{
    const char *name = append ? "append" : "write";
    if (argc < 3) {
        kprintf("usage: %s <file> <text...>\n", name);
        return;
    }

    char text[LINE_MAX + 2];
    uint32_t len = 0;
    for (int i = 2; i < argc; i++) {
        uint32_t wl = (uint32_t)strlen(argv[i]);
        if (len + wl + 2 > sizeof text) {      /* word + space/newline + room */
            kprintf("%s: text is too long\n", name);
            return;
        }
        if (i > 2)
            text[len++] = ' ';
        memcpy(text + len, argv[i], wl);
        len += wl;
    }
    text[len++] = '\n';

    int r = vfs_write_file(argv[1], text, len, append);
    if (r < 0)
        kprintf("%s: %s: %s\n", name, argv[1], vfs_strerror(r));
    else
        kprintf("%s %d bytes %s %s\n", append ? "appended" : "wrote", r,
                "to", argv[1]);
}

static void cmd_rm(int argc, char *argv[])
{
    if (argc < 2) {
        kprintf("usage: rm <file>\n");
        return;
    }
    int r = vfs_remove(argv[1]);
    if (r < 0)
        kprintf("rm: %s: %s\n", argv[1], vfs_strerror(r));
    else
        kprintf("removed %s\n", argv[1]);
}

static void cmd_mem(void)
{
    uint32_t free_f  = pmm_free_frames();
    uint32_t total_f = pmm_total_frames();

    kprintf("frames: %u free of %u (%u KiB free of %u KiB)\n",
            free_f, total_f, free_f * 4, total_f * 4);
    kprintf("heap:   %u bytes used, %u bytes free\n",
            heap_used_bytes(), heap_free_bytes());
}

static void cmd_uptime(void)
{
    kprintf("up %u seconds (%u ticks)\n", timer_uptime_seconds(), timer_ticks());
}

/*
 * run: start /bin/<name> as a user program and wait until it is gone.
 * elf_spawn prints its own reason if it fails. The kernel prints the exit
 * line when the program ends, so we print nothing after the wait.
 */
static void cmd_run(int argc, char *argv[])
{
    if (argc < 2 || argv[1][0] == 0) {
        kprintf("run: missing program name\n");
        return;
    }
    const char *name = argv[1];
    if (strchr(name, '/') != 0) {
        kprintf("run: name must not contain '/'\n");
        return;
    }
    if (strlen(name) > NAME_MAX) {
        kprintf("run: name is too long (max %u chars)\n", (uint32_t)NAME_MAX);
        return;
    }

    char path[5 + NAME_MAX + 1];
    memcpy(path, "/bin/", 5);
    memcpy(path + 5, name, strlen(name) + 1);

    int id = elf_spawn(path);
    if (id < 0) {
        kprintf("run: could not start %s\n", name);
        return;
    }

    /* Nap while the program lives so the CPU goes to it. */
    while (task_alive((uint32_t)id))
        task_sleep(20);
}

/* ---------- the main loop ---------- */

void shell_main(void)
{
    char line[LINE_MAX];
    char *argv[MAX_WORDS];

    kprintf("SinOS shell. Type 'help' for commands.\n");

    for (;;) {
        kprintf("sinos> ");
        read_line(line);

        int argc = split_words(line, argv);
        if (argc == 0)
            continue;                /* empty line: just prompt again */

        const char *cmd = argv[0];
        if      (strcmp(cmd, "help") == 0)   cmd_help();
        else if (strcmp(cmd, "clear") == 0)  vga_clear();
        else if (strcmp(cmd, "echo") == 0)   cmd_echo(argc, argv);
        else if (strcmp(cmd, "ls") == 0)     cmd_ls(argc, argv);
        else if (strcmp(cmd, "cat") == 0)    cmd_cat(argc, argv);
        else if (strcmp(cmd, "write") == 0)  cmd_write(argc, argv, 0);
        else if (strcmp(cmd, "append") == 0) cmd_write(argc, argv, 1);
        else if (strcmp(cmd, "rm") == 0)     cmd_rm(argc, argv);
        else if (strcmp(cmd, "ps") == 0)     task_list();
        else if (strcmp(cmd, "game") == 0)   game_main();
        else if (strcmp(cmd, "mem") == 0)    cmd_mem();
        else if (strcmp(cmd, "uptime") == 0) cmd_uptime();
        else if (strcmp(cmd, "run") == 0)    cmd_run(argc, argv);
        else kprintf("%s: unknown command. Type 'help'.\n", cmd);
    }
}
