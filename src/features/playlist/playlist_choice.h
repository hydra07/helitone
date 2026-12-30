#ifndef PLAYLIST_CHOICE_H
#define PLAYLIST_CHOICE_H

#include <SDL2/SDL.h>
#include <stdbool.h>

/* The page that asks which playlist a song belongs in, a new one or one there is, and puts it there. `folder`: all songs
 * in it. What the page before is to say about it, or NULL when it was left. */
const char* PlaylistChoice_run(SDL_Surface* screen, const char* path, const char* name, bool folder);

#endif
