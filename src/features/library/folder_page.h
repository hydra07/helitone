#ifndef FOLDER_PAGE_H
#define FOLDER_PAGE_H

#include <SDL2/SDL.h>

#include "page.h"

#define MUSIC_FOLDER CARD_PATH "/Music"

/* The music on the card, folder by folder: the first tab of the library. It opens where it was left. */
PageEnd FolderPage_run(SDL_Surface* screen);
/* ... or on this song the next time */
void FolderPage_show(const char* path);

#endif
