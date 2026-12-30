#ifndef QUEUE_PAGE_H
#define QUEUE_PAGE_H

#include <SDL2/SDL.h>

#include "page.h"

// The songs that come after this one, over the player page: choose one, or take one out.
PageEnd QueuePage_run(SDL_Surface* screen);

#endif
