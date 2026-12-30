#ifndef __MODULE_RADIO_H__
#define __MODULE_RADIO_H__

#include <SDL2/SDL.h>
#include "page.h"

// Run the online radio module
// Handles: Station list, playback, adding stations from curated list
PageEnd RadioModule_run(SDL_Surface* screen);

#endif
