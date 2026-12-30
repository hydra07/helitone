#ifndef TIMER_PANEL_H
#define TIMER_PANEL_H

#include <stdbool.h>
#include <SDL2/SDL.h>

/*
 * The sleep timer over a page that plays: a panel at its foot, made like the menu it is opened from,
 * with how long the music goes on, large, and a rail to change it.
 *
 *   LEFT, RIGHT  another length; held, on and on
 *   A            from now on it counts
 *   X            off, when it was on
 *   B            back, nothing has changed
 *
 * The page stays in sight and goes on: the panel lies over it as GPU sprites.
 */
void TimerPanel_open(SDL_Surface* screen);
/* It takes all input while it is open. */
bool TimerPanel_isOpen(void);
/* `said`: what the page is to say about what was chosen, or NULL. */
void TimerPanel_handleInput(const char** said);

/* A moon, `size` high, in one colour: the sign of the timer. */
void TimerPanel_drawMoon(SDL_Surface* picture, int x, int y, int size, SDL_Color color);

#endif
