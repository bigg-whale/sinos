/*
 * game.c: Sin Snake.
 *
 * The idea:
 *   The screen is a chessboard of small squares ("cells"), each 8 x 8
 *   pixels. The snake is a list of cells: head first, tail last. Every
 *   "step" (a tenth of a second or so) the snake moves one cell: we add a
 *   new head cell in front and drop the last cell at the back. Like a
 *   train on a track: the engine moves forward and the last carriage
 *   leaves the spot it was on. When the snake eats food we simply do NOT
 *   drop the last cell that step, so the train gets one carriage longer.
 *
 * The game loop (what every game does):
 *   1. read the keys   2. move things   3. draw the whole picture
 *   4. wait a little, then do it all again.
 *   The waiting is what sets the speed. A shorter wait = a faster snake.
 *
 * Drawing: everything is drawn into the hidden back buffer, and
 * gfx_present() shows the finished picture once per step (no flicker).
 *
 * Keys: arrows or W A S D steer, P pauses, Q or Esc quits, Space plays
 * again after game over. Keys also arrive from the serial port, so a test
 * script can play the game by typing.
 *
 * High score: kept as plain text (a number) in /disk/snake.hi. It is read
 * when the game starts and written once, when you quit. If there is no
 * disk, we just start from 0 and nothing breaks.
 */

#include <stdint.h>
#include "game.h"
#include "gfx.h"
#include "vga.h"
#include "keyboard.h"
#include "shell.h"
#include "task.h"
#include "timer.h"
#include "vfs.h"
#include "kprintf.h"

/* ---------- the board ---------- */

#define CELL      8                       /* one cell is 8 x 8 pixels */
#define COLS      (GFX_WIDTH / CELL)      /* 40 cells across */
#define ROWS      (GFX_HEIGHT / CELL)     /* 25 cells down */
#define TOP_ROWS  2                       /* top 16 pixels = status bar */
#define MAX_LEN   (COLS * ROWS)

/* The walls are the outer ring of the play area. The free cells are the
 * ones inside: columns 1..COLS-2 and rows TOP_ROWS+1..ROWS-2. */
#define WALL_L    0
#define WALL_R    (COLS - 1)
#define WALL_T    TOP_ROWS
#define WALL_B    (ROWS - 1)

#define START_DELAY_MS 150
#define MIN_DELAY_MS   50
#define SPEEDUP_MS     10                 /* faster by this much every 5 points */

#define HISCORE_PATH   "/disk/snake.hi"

/* Colours (names from vga.h). */
#define COL_BG      BLACK
#define COL_WALL    DARK_GREY
#define COL_HEAD    YELLOW
#define COL_BODY    LIGHT_GREEN
#define COL_FOOD    LIGHT_RED
#define COL_BAR     BLUE
#define COL_TEXT    WHITE

enum { DIR_UP, DIR_DOWN, DIR_LEFT, DIR_RIGHT };

/* The snake. Cell 0 is the head. */
static uint8_t snake_x[MAX_LEN];
static uint8_t snake_y[MAX_LEN];
static int     snake_len;
static int     dir;                       /* the way it moves now */
static int     food_x, food_y;
static uint32_t score;
static uint32_t best;
static uint32_t delay_ms;

/* ---------- a tiny random number maker ---------- */

/*
 * A "linear congruential generator": multiply, add, keep the low bits. The
 * numbers look random but are really a fixed recipe. Like shuffling a deck
 * the same way every time: only the starting card (the seed) differs. We
 * seed it from the clock, so each game starts differently.
 */
static uint32_t rng_state;

static uint32_t rng_next(void)
{
    rng_state = rng_state * 1664525u + 1013904223u;
    return rng_state >> 8;                /* the low bits are the least random */
}

/* ---------- numbers as text ---------- */

/* Write n in decimal into out (needs 11 bytes). Returns the length. */
static int number_to_text(uint32_t n, char *out)
{
    char tmp[11];
    int i = 0, len = 0;
    do {
        tmp[i++] = (char)('0' + n % 10);
        n /= 10;
    } while (n > 0);
    while (i > 0)
        out[len++] = tmp[--i];
    out[len] = 0;
    return len;
}

/* Pieces for building the status line without printf. */
static int append_text(char *out, int len, const char *s)
{
    while (*s)
        out[len++] = *s++;
    out[len] = 0;
    return len;
}

/* ---------- the high score file ---------- */

static uint32_t load_best(void)
{
    char buf[16];
    uint32_t value = 0;

    int fd = vfs_open(HISCORE_PATH);
    if (fd < 0)
        return 0;                         /* no disk or no file: start at 0 */
    int n = vfs_read(fd, buf, sizeof(buf) - 1);
    vfs_close(fd);
    if (n <= 0)
        return 0;

    for (int i = 0; i < n; i++) {
        if (buf[i] < '0' || buf[i] > '9')
            break;                        /* stop at the newline or junk */
        value = value * 10 + (uint32_t)(buf[i] - '0');
        if (value > 999999)
            return 0;                     /* silly number: treat as bad file */
    }
    return value;
}

static void save_best(uint32_t value)
{
    char text[12];
    int len = number_to_text(value, text);
    text[len++] = '\n';
    /* If the disk is missing the write just fails. That is fine. */
    vfs_write_file(HISCORE_PATH, text, (uint32_t)len, 0);
}

/* ---------- the game rules ---------- */

static int cell_has_snake(int x, int y, int skip_tail)
{
    int count = skip_tail ? snake_len - 1 : snake_len;
    for (int i = 0; i < count; i++)
        if (snake_x[i] == x && snake_y[i] == y)
            return 1;
    return 0;
}

/* Put the food on a random free cell. Returns 0 if the yard is full. */
static int place_food(void)
{
    int free_cells = (WALL_R - WALL_L - 1) * (WALL_B - WALL_T - 1) - snake_len;
    if (free_cells <= 0)
        return 0;
    for (;;) {
        int x = WALL_L + 1 + (int)(rng_next() % (WALL_R - WALL_L - 1));
        int y = WALL_T + 1 + (int)(rng_next() % (WALL_B - WALL_T - 1));
        if (!cell_has_snake(x, y, 0)) {
            food_x = x;
            food_y = y;
            return 1;
        }
    }
}

static void new_round(void)
{
    snake_len = 4;
    int mx = COLS / 2, my = (WALL_T + WALL_B) / 2;
    for (int i = 0; i < snake_len; i++) {     /* head at the right end */
        snake_x[i] = (uint8_t)(mx - i);
        snake_y[i] = (uint8_t)my;
    }
    dir = DIR_RIGHT;
    score = 0;
    delay_ms = START_DELAY_MS;
    place_food();
}

/* ---------- drawing ---------- */

static void draw_cell(int x, int y, uint8_t colour)
{
    gfx_fill_rect(x * CELL, y * CELL, CELL, CELL, colour);
}

static void draw_frame(void)
{
    gfx_clear(COL_BG);

    /* status bar */
    gfx_fill_rect(0, 0, GFX_WIDTH, TOP_ROWS * CELL, COL_BAR);
    char line[40];
    char num[12];
    int len = append_text(line, 0, "SCORE ");
    number_to_text(score, num);
    len = append_text(line, len, num);
    len = append_text(line, len, "  BEST ");
    number_to_text(best, num);
    append_text(line, len, num);
    gfx_draw_text(8, 0, line, COL_TEXT);

    /* walls */
    for (int x = WALL_L; x <= WALL_R; x++) {
        draw_cell(x, WALL_T, COL_WALL);
        draw_cell(x, WALL_B, COL_WALL);
    }
    for (int y = WALL_T; y <= WALL_B; y++) {
        draw_cell(WALL_L, y, COL_WALL);
        draw_cell(WALL_R, y, COL_WALL);
    }

    /* food (a smaller square so it looks different from the snake) */
    gfx_fill_rect(food_x * CELL + 1, food_y * CELL + 1, CELL - 2, CELL - 2, COL_FOOD);

    /* snake: body first, head last so the head is on top */
    for (int i = snake_len - 1; i >= 0; i--)
        draw_cell(snake_x[i], snake_y[i], i == 0 ? COL_HEAD : COL_BODY);
}

/* Draw text in the middle of the screen. */
static void draw_centered(int y, const char *s, uint8_t colour)
{
    int len = 0;
    while (s[len])
        len++;
    gfx_draw_text((GFX_WIDTH - len * GFX_FONT_W) / 2, y, s, colour);
}

/* ---------- input ---------- */

/* What the player did, as one answer. */
enum { ACT_NONE, ACT_UP, ACT_DOWN, ACT_LEFT, ACT_RIGHT, ACT_PAUSE, ACT_QUIT, ACT_SPACE };

static int key_to_action(int c)
{
    switch (c) {
    case KEY_UP:    case 'w': case 'W': return ACT_UP;
    case KEY_DOWN:  case 's': case 'S': return ACT_DOWN;
    case KEY_LEFT:  case 'a': case 'A': return ACT_LEFT;
    case KEY_RIGHT: case 'd': case 'D': return ACT_RIGHT;
    case 'p': case 'P':                 return ACT_PAUSE;
    case 'q': case 'Q': case KEY_ESC:   return ACT_QUIT;
    case ' ':                           return ACT_SPACE;
    default:                            return ACT_NONE;
    }
}

static int opposite(int a, int b)
{
    return (a == DIR_UP && b == DIR_DOWN) || (a == DIR_DOWN && b == DIR_UP) ||
           (a == DIR_LEFT && b == DIR_RIGHT) || (a == DIR_RIGHT && b == DIR_LEFT);
}

/* ---------- one round ---------- */

/* Results of a round. */
enum { ROUND_OVER, ROUND_QUIT };

/*
 * Play until the snake dies (ROUND_OVER) or the player quits (ROUND_QUIT).
 * "wanted" is the direction chosen during the current step. It only counts
 * when the step ends, and a 180-degree turn is never accepted, so you
 * cannot flip into your own neck.
 */
static int play_round(void)
{
    int paused = 0;
    new_round();                          /* sets dir, so read it after */
    int wanted = dir;
    draw_frame();
    gfx_present();

    uint32_t next_step = timer_ticks() + delay_ms / 10;

    for (;;) {
        /* Read ALL waiting keys. The last good direction wins. */
        int c;
        while ((c = shell_poll_char()) >= 0) {
            int act = key_to_action(c);
            if (act == ACT_QUIT)
                return ROUND_QUIT;
            if (act == ACT_PAUSE) {
                paused = !paused;
                if (paused) {
                    draw_frame();
                    draw_centered(88, "PAUSED", COL_TEXT);
                    gfx_present();
                } else {
                    next_step = timer_ticks() + delay_ms / 10;
                }
            } else if (act >= ACT_UP && act <= ACT_RIGHT && !paused) {
                int d = act - ACT_UP;     /* ACT_UP.. match DIR_UP.. in order */
                if (!opposite(d, dir))
                    wanted = d;
            }
        }

        /* Not time to move yet (or paused): rest the CPU a moment. */
        if (paused || (int32_t)(timer_ticks() - next_step) < 0) {
            task_sleep(10);
            continue;
        }
        next_step += delay_ms / 10;
        if ((int32_t)(timer_ticks() - next_step) > 0)
            next_step = timer_ticks();    /* we fell behind: do not catch up in a burst */

        /* Move the snake one cell. */
        dir = wanted;
        int nx = snake_x[0], ny = snake_y[0];
        if (dir == DIR_UP)         ny--;
        else if (dir == DIR_DOWN)  ny++;
        else if (dir == DIR_LEFT)  nx--;
        else                       nx++;

        if (nx <= WALL_L || nx >= WALL_R || ny <= WALL_T || ny >= WALL_B)
            return ROUND_OVER;                        /* hit a wall */

        int eats = (nx == food_x && ny == food_y);
        /* The tail cell moves away this step, so it is safe to enter,
         * unless we are eating (then the tail stays). */
        if (cell_has_snake(nx, ny, !eats))
            return ROUND_OVER;                        /* bit ourselves */

        if (eats && snake_len < MAX_LEN)
            snake_len++;
        for (int i = snake_len - 1; i > 0; i--) {     /* everyone shifts back one */
            snake_x[i] = snake_x[i - 1];
            snake_y[i] = snake_y[i - 1];
        }
        snake_x[0] = (uint8_t)nx;
        snake_y[0] = (uint8_t)ny;

        if (eats) {
            score++;
            if (score > best)
                best = score;
            if (score % 5 == 0 && delay_ms > MIN_DELAY_MS)
                delay_ms -= SPEEDUP_MS;
            if (!place_food())
                return ROUND_OVER;                    /* yard is full: you won! */
        }

        draw_frame();
        gfx_present();
    }
}

/* ---------- the entry point ---------- */

void game_main(void)
{
    uint32_t saved_best = load_best();
    best = saved_best;
    rng_state = timer_ticks() * 2654435761u + 12345u;

    gfx_enter();

    for (;;) {
        if (play_round() == ROUND_QUIT)
            break;

        /* Game over: show it and wait for Space (again) or Q (quit). */
        draw_frame();
        draw_centered(80, "GAME OVER", COL_TEXT);
        draw_centered(100, "SPACE: again  Q: quit", COL_TEXT);
        gfx_present();

        int again = 0, quit = 0;
        while (!again && !quit) {
            int c = shell_poll_char();
            if (c < 0) {
                task_sleep(10);
                continue;
            }
            int act = key_to_action(c);
            if (act == ACT_SPACE)
                again = 1;
            else if (act == ACT_QUIT)
                quit = 1;
        }
        if (quit)
            break;
    }

    gfx_leave();                          /* always: back to the text screen */

    if (best > saved_best)
        save_best(best);
    kprintf("game: score %u, best %u\n", (unsigned)score, (unsigned)best);
}
