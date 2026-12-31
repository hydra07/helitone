#ifndef ASK_H
#define ASK_H

#include <SDL2/SDL.h>
#include <stdbool.h>

/* A question over the page, until it is answered: A is a yes, B a no, and so is the screen going off. `yes`: what A does then, in a word ("DELETE"). The page has to be painted
 * again after it. */
bool Ask_sure(SDL_Surface* screen, const char* title, const char* text, const char* yes);

#endif
