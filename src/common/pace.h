#ifndef HELITONE_PACE_H
#define HELITONE_PACE_H

#include <stdbool.h>
#include <stdint.h>

/* How fast the loop of the pages runs, and the processor with it (cpu_governor.h says when, this does it). UI thread. */

void Pace_start(void);
void Pace_finish(void);		  /* the whole range, for whatever runs next */
void Pace_setMost(bool on);	  /* always as fast as it can (Settings) */
void Pace_boost(uint32_t ms); /* something heavy comes now */
void Pace_button(void);		  /* somebody pressed one */
void Pace_dark(bool on);

/* Half as many frames: nobody has pressed anything for a while, and nothing moves that has to be smooth. */
bool Pace_isQuiet(void);
void Pace_stayFast(uint32_t ms); /* not in the next `ms`: something moves that is no page */

void Pace_frame(void);	  /* the rest of a frame's time, on a page that is seen */
void Pace_darkPass(void); /* one look at the clock of the processor; no waiting */

#endif
