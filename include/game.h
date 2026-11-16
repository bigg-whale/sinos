/*
 * game.h: Sin Snake, a small game for the graphics screen.
 *
 * You steer a snake around a walled yard and eat food to grow. Hit a wall
 * or your own tail and the game is over. It is the same idea as the old
 * phone game, but this one is drawn with our own pixel code (gfx.h).
 */

#ifndef SINOS_GAME_H
#define SINOS_GAME_H

/* Play Sin Snake until the player quits (Q or Esc). Switches to graphics
 * mode on entry and always switches back to text mode before returning.
 * Runs inside the calling task (the shell), so it returns to the shell. */
void game_main(void);

#endif
