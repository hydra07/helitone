#ifndef HELITONE_PLAYING_H
#define HELITONE_PLAYING_H

#include <SDL2/SDL.h>
#include <stdbool.h>
#include <stddef.h>
#include "playback/playback_types.h"

/* What plays, for a page that is not its own: whatever it is. UI thread. */

bool Playing_read(PlaybackSnapshot* s); /* false: there is no service yet */
bool Playing_isOn(void);				/* it is heard, or will be in a moment */

/* It rests or goes on; when nothing is there the last station begins again. False: nothing was done. */
bool Playing_toggle(void);
bool Playing_skip(int step); /* another song or station, 1 or -1. False: there is none */
void Playing_rest(void);	 /* a pause, and a station ends: it has none */

/* ---- leaving the app while it plays (core/background.h) */

/* True: leave now. False: a sheet asks whether the music is to go on; its answer comes with Page_input. */
bool Playing_mayLeave(SDL_Surface* screen);
bool Playing_leave(SDL_Surface* screen, bool say_why); /* it goes on without the app. False: it cannot */
bool Playing_wasLeft(char* station, size_t size);	   /* that was done; the station's address, or "" for songs */

#endif
