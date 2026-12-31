#ifndef COLLECTION_PAGE_H
#define COLLECTION_PAGE_H

#include <SDL2/SDL.h>

#include "page.h"

/* The music on the card by album, artist and genre, by what its tags say (core/music_index.h): the second tab of the
 * library. The card is looked through on a thread each time it opens; meanwhile there is what was known the last time. */
PageEnd CollectionPage_run(SDL_Surface* screen);
void CollectionPage_quit(void);

#endif
