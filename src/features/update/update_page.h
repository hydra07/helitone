#ifndef UPDATE_PAGE_H
#define UPDATE_PAGE_H

#include <SDL2/SDL.h>

#include "page.h"

/* What is new in the version that is out, fetching it, and beginning again with it. PAGE_QUIT: the app is to end (or to begin again,
 * Update_startsAgain). */
PageEnd UpdatePage_run(SDL_Surface* screen);

#endif
