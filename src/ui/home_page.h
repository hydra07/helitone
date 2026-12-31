#ifndef HOME_PAGE_H
#define HOME_PAGE_H

#include <SDL2/SDL.h>
#include <stdbool.h>

/* The first page: what plays, or was heard last, and the sections beside it (home.h has how it looks). */
typedef enum { HOME_LEAVE = -1,
			   HOME_PLAYER,
			   HOME_LIBRARY,
			   HOME_RADIO,
			   HOME_PODCASTS,
			   HOME_SETTINGS,
			   HOME_SEARCH /* X, from any of them */ } HomeChoice;

/* What stands in the first place */
typedef enum { HOME_FIRST_NOTHING,
			   HOME_FIRST_LAST /* where one can go on */,
			   HOME_FIRST_NOW } HomeFirst;

HomeChoice HomePage_run(SDL_Surface* screen);
void HomePage_say(const char* text); /* a line on it, the next time it is there; NULL: nothing */
/* A station that was stopped from there is still the one of the first place. */
bool HomePage_stationWaits(void);

#endif
