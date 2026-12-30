#ifndef HELITONE_OVER_PAGE_H
#define HELITONE_OVER_PAGE_H

#include <SDL2/SDL.h>

/* What lies over a page for a moment. */

/* The pages whose buttons can be read about; a page hands it to Page_input. */
typedef enum { HELP_NONE,
			   HELP_MUSIC,
			   HELP_RADIO,
			   HELP_PODCAST,
			   HELP_PHONE } HelpPage;
void Over_help(SDL_Surface* screen, HelpPage page);

/* White on black, right before the screen goes off. */
void Over_goesDark(SDL_Surface* screen);	/* the music goes on; how to have the screen back */
void Over_goesToSleep(SDL_Surface* screen); /* the whole device does */

#endif
