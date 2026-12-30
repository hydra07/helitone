#ifndef SONG_PAGE_H
#define SONG_PAGE_H

#include <SDL2/SDL.h>

#include "page.h"

/* The page of a song, for as long as one plays or somebody leaves it with B: the sound goes on then. What is played, and
 * why something could not be, is local_play.h's. */
PageEnd SongPage_run(SDL_Surface* screen);

#endif
