#ifndef MODULE_SEARCH_H
#define MODULE_SEARCH_H

#include <SDL2/SDL.h>

#include "page.h"

/* Songs by name: the words are typed once, and L1/R1 change between those on the card, those from the net
 * and those of SoundCloud, which is asked when somebody goes there, or when the other one does not answer.
 * From the net is one list: songs as they were published come first, then what else there is to hear, such
 * as other versions, concerts and long mixes. */
typedef enum { SEARCH_CARD,
			   SEARCH_ONLINE,
			   SEARCH_CLOUD,
			   SEARCH_GROUPS } SearchGroup;

/* `first`: what is shown first, of what was found. Returns when it was left: PAGE_BACK to
 * the page before. */
PageEnd SearchModule_run(SDL_Surface* screen, SearchGroup first);
/* The same for words that need not be typed, from the player's page: a song that is chosen plays, and that is the way back to it. */
PageEnd SearchModule_runFor(SDL_Surface* screen, SearchGroup first, const char* words);

#endif
