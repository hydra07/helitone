#ifndef UI_SLEEVE_H
#define UI_SLEEVE_H

#include <stdbool.h>
#include <stdint.h>
#include <SDL2/SDL.h>

/*
 * The Now Playing artwork: the cover is the sleeve, sharp and whole, and its
 * record shows on the right.
 *   - every track turns the record once: it goes into the sleeve, the cover
 *     changes if there is a new one, and it comes back out turning;
 *   - a pause slides it most of the way in;
 *   - otherwise it is still.
 *
 * It is GPU sprites (ui_sprites.h) for a part of the page. The firmware's sprites do
 * not turn, so the strip of the record that shows is painted for every frame of a turn;
 * the rest only moves.
 */

/* Pixels the record takes to the right of a sleeve `side` wide. */
int Sleeve_recordWidth(int side);
/* A new track: `backwards` after PREV. */
void Sleeve_nextTrack(bool backwards);
/* What it shows from now on, each time the page is painted. `id` names the cover ("" for
 * none); with `keep` the last one stays while a new track's cover is loading; without
 * `record` it is only a cover. `side` is the sleeve's in the cover view and `small_side`
 * beside the lyrics. False: there is nothing to show. */
bool Sleeve_set(SDL_Surface* artwork, const char* id, bool keep, bool record, bool playing, int side,
				int small_side);
bool Sleeve_hasArtwork(void);
/* Its sprites, with the sleeve at `place` of any size between the two; `record` is how
 * much of the record may show, 0..1. True: it looks different in the next frame. */
bool Sleeve_list(SDL_Rect place, float record, float strength);
/* Its record alone, whole and as large as one likes, turned by so much. False: there is none, or the GPU cannot turn it. */
bool Sleeve_listRecord(SDL_Point middle, int side, float angle, float strength);
void Sleeve_release(void);

#endif
