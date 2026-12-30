#ifndef HELITONE_DARK_H
#define HELITONE_DARK_H

#include <SDL2/SDL.h>
#include <stdbool.h>
#include <stdint.h>

/* The screen is off and the music goes on: nothing is drawn, nothing is fetched that only the eye would miss, and the
 * loop looks about once a second. UI thread, but for the last part. */

/* ---- it comes: a line on black says so for some seconds (Over_goesDark), unless somebody pressed the power button */
void Dark_touched(void); /* a button: the time until it comes begins again */
uint32_t Dark_untouchedMs(void);
bool Dark_comes(void);	  /* the time is over, or the power button was pressed: announced from now on */
void Dark_announce(void); /* SELECT */
bool Dark_isAnnounced(void);
bool Dark_isDue(void); /* announced long enough. True once; then the page clears itself and calls Dark_begin */
void Dark_callOff(void);

/* ---- it is dark */
void Dark_begin(void);
void Dark_wait(void);		 /* until a button is pressed, or something is to be looked at */
bool Dark_wakePressed(void); /* the power button, or SELECT and A; also when the device has slept, or the app is to go */
void Dark_end(void);
void Dark_light(void); /* with the first frame, not before: whoever presents it calls this */

/* ---- for a page without a player: all of the above, from Page_input. */
struct PageInput;
bool Dark_overPage(SDL_Surface* screen, bool player_page, struct PageInput* in); /* true: the page has nothing to do now */
bool Dark_isOverPage(void);

/* ---- for work on other threads */
bool Dark_is(void);
volatile bool* Dark_flag(void); /* the same, for whoever stops when a flag is set */
/* It has not been dark since Dark_count() was this: what was begun then is still wanted. */
uint32_t Dark_count(void);
bool Dark_notSince(uint32_t count);

#endif
