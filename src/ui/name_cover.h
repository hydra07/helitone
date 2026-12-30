#ifndef NAME_COVER_H
#define NAME_COVER_H

#include <stdint.h>
#include <SDL2/SDL.h>

/*
 * A cover for what has none: a radio station, a show whose picture cannot be had, a song
 * nobody knows. Its colours and its letters come from a name, so the same one looks the
 * same on every page and every day, and all that takes its colours from a cover (the page
 * behind it, the visualiser, the card on Home) has some.
 *
 * All of it is for the UI thread.
 */

/* `side` wide with corners of `radius`. In its middle are the first letters of `name` or,
 * if there is one, `glyph`. The last ones made are kept; valid until the next call, for
 * longer with UICover_share. NULL without memory. */
SDL_Surface* NameCover_get(const char* name, SDL_Surface* glyph, int side, int radius);
/* The same ground with the whole name on it, at the foot: for where nothing else says it. To be freed. */
SDL_Surface* NameCover_named(const char* name, int side);
/* Names the picture, whatever its size. */
uint64_t NameCover_id(const char* name);
/* The first letters of up to two of its words, `out` ends with a zero. */
void NameCover_letters(const char* name, char out[12]);
/* The screen goes off, or the app ends. */
void NameCover_release(void);

#endif
