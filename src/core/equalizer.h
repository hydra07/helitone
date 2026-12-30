#ifndef EQUALIZER_H
#define EQUALIZER_H

#include <stdbool.h>
#include <stddef.h>

#include "nxav/sound_shape.h"

/* An equalizer for each way the sound can go, for no two of them sound alike: the speaker, whatever is on a wire, and a
 * headset. For each one of what comes with the app, ten bands of the listener's own, or a file in EQUALIZER_FOLDER as AutoEq,
 * Equalizer APO and others write them (nxav/sound_shape.h). From any thread. */
#define EQUALIZER_FOLDER CARD_PATH "/Helitone/Equalizer"

typedef enum { EQUALIZER_SPEAKER,
			   EQUALIZER_WIRE,
			   EQUALIZER_HEADSET,
			   EQUALIZER_WAYS } EqualizerWay;
#define EQUALIZER_BANDS 10
#define EQUALIZER_MOST_DB 12
extern const float Equalizer_hz[EQUALIZER_BANDS];

void Equalizer_open(void);
void Equalizer_close(void); /* writes down what has changed */
void Equalizer_tick(void);	/* the same, a moment after the last change */
EqualizerWay Equalizer_wayNow(void);
void Equalizer_look(void); /* for the files that are there now */

/* The one that is chosen, in the user's language */
void Equalizer_name(EqualizerWay way, char* name, size_t size);
void Equalizer_step(EqualizerWay way, int by);
/* How it is there, with a preamp that lets nothing clip */
void Equalizer_shape(EqualizerWay way, SoundShape* shape);
/* Changes with everything of the above */
unsigned Equalizer_stamp(void);

/* One of the ten bands so much louder: from what is chosen now on it becomes the listener's own */
void Equalizer_turn(EqualizerWay way, int band, int by_db);
void Equalizer_flatten(EqualizerWay way);

#endif
