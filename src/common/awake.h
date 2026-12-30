#ifndef HELITONE_AWAKE_H
#define HELITONE_AWAKE_H

#include <SDL2/SDL.h>
#include <stdbool.h>
#include <stdint.h>

/* Whether the device may go to sleep, how it does, and the power button. UI thread, but for Awake_hold. */

/* ---- it does not go to sleep by itself */
void Awake_forPlaying(bool on); /* a page that plays; off only counts once nothing plays */
void Awake_hold(bool on);		/* something is being saved. Any thread, as often off as on */
void Awake_letGo(void);			/* whatever was held: the app ends */

/* ---- a page that is seen: once in every pass. A press of the power button is taken here while something plays: it only
 * turns the screen off, for a sleep would end the music. */
void Awake_tick(SDL_Surface* screen, bool* dirty);
void Awake_soon(void);							/* the timer has run out: now, without the usual wait */
bool Awake_powerTapped(void);					/* it was, and nobody has turned the screen off for it yet */
bool Awake_takeTap(void);						/* it was just now, and this is what is done about it */
const char* Awake_note(char* out, size_t size); /* what the last sleep was like, once; NULL */

/* ---- in the dark */
void Awake_tickDark(void); /* silence that lasts: sleep. Comes back when somebody has woken it */
bool Awake_wakes(void);	   /* the power button was pressed, or the device has slept meanwhile */
void Awake_lightAgain(void);

#endif
