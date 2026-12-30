#ifndef SHOW_VIEWS_H
#define SHOW_VIEWS_H

#include <SDL2/SDL.h>
#include <stdbool.h>

#include "shows.h"
#include "nxui/app/ui_media_rows.h"

/* How shows and episodes look: the shelves, the rows, their pictures. The same for every source. */

/* Two shelves: what was begun (wide cards), and what is followed. One number counts through both. */
int ShowShelves_navigate(int selected, bool* moved);
void ShowShelves_paint(SDL_Surface* screen, int selected);
int ShowShelves_begun(void); /* so many of what was begun are on them, first */

SDL_Surface* Show_picture(const Show* show, int size);
/* Its own, or one made from its name. NULL for the moment until the card has answered. */
SDL_Surface* Show_shelfPicture(const Show* show, int size, int radius);
void Episode_row(const Episode* episode, bool pictures, UIMediaRow* row); /* pictures: of its show, among those of others */
void FoundShow_row(const FoundShow* found, UIMediaRow* row);

/* The picture of what plays, as a file that may still be on its way */
void Episode_artwork(const Episode* episode, char* file, size_t size);

#endif
