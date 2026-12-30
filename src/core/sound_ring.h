#ifndef SOUND_RING_H
#define SOUND_RING_H

#include <stdbool.h>
#include <stdint.h>

/* Sound (two channels of 16 bits) on its way from one thread, which makes it, to another one, which plays it. Neither of
 * them waits for the other or takes a lock. The counters only go up, over their end as well: `size` is a power of 2. */
typedef struct {
	int16_t* sound;
	unsigned size;		 /* in frames */
	unsigned put, taken; /* each is written by one of the two */
	unsigned dropped;	 /* all before this one is not to be heard any more; written by who makes it */
} SoundRing;

bool SoundRing_make(SoundRing* ring, unsigned size);
void SoundRing_free(SoundRing* ring);
void SoundRing_empty(SoundRing* ring); /* while neither of them is there */
unsigned SoundRing_level(const SoundRing* ring);

/* Who makes it. How many frames had room */
unsigned SoundRing_put(SoundRing* ring, const int16_t* frames, unsigned count);
void SoundRing_drop(SoundRing* ring); /* all that is in it */
/* Who plays it. How many there were */
unsigned SoundRing_take(SoundRing* ring, int16_t* frames, unsigned count);

#endif
