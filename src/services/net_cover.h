#ifndef NET_COVER_H
#define NET_COVER_H

#include <SDL2/SDL.h>
#include <stdbool.h>
#include <stddef.h>

/* The one picture of what plays now, where the card has none: a song's cover from the net, or the picture of the film
 * its sound is from. It is looked for in the background, and what was found stays on the card. From any thread; nothing
 * here waits for the net. */
void NetCover_look(const char* artist, const char* title, int seconds); /* one of them may be "", and 0: nobody knows how long it is */
void NetCover_lookFilm(const char* id);									/* of YouTube */
void NetCover_drop(void);												/* something else plays: there is none, and none is looked for */
bool NetCover_isLooking(void);
bool NetCover_poll(void);		  /* true once after it has become another one, or none */
SDL_Surface* NetCover_hold(void); /* NULL: there is none. It stays the same until ... */
void NetCover_letGo(void);		  /* ... this, which has to follow soon */
void NetCover_setDark(bool dark); /* in the dark nobody looks for one; afterwards it goes on */

/* A film's id out of the name of a file that was saved from there: "Title [abcdefghijk].m4a" */
bool NetCover_filmOf(const char* path, char id[12]);

#define NET_COVERS_FOLDER CARD_PATH "/.cache/albumart"

#endif
