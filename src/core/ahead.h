#ifndef AHEAD_H
#define AHEAD_H

#include <stdbool.h>
#include <stdint.h>

/* When the net is asked for the songs that come next, while nobody looks at the screen.
 *
 * What the Wi-Fi costs is hardly what it brings but how long it stays awake for it, and how often it has to be woken. A song is there in
 * a second or two and lasts for minutes. So they are fetched many at a time, one after the other, and then none until what
 * is there is nearly used up: the Wi-Fi works for some seconds and can rest for the better part of an hour.
 *
 *   it begins    when less than AHEAD_LOW_S of music is left (enough to try again for a while where the net is bad),
 *                or when somebody else has woken it anyway (`awake`)
 *   it ends      with AHEAD_FULL_S of music, or when the memory for it is full
 *
 * It does not lock, wait or look at a clock. */
#define AHEAD_LOW_S (4 * 60)
#define AHEAD_FULL_S (50 * 60)
#define AHEAD_WORTH_S (25 * 60) /* with less than that it is filled up while the net is there for something else */
#define AHEAD_SONGS 16			/* so many are looked at */

typedef struct {
	bool here;	   /* whole, in memory or on the card: it needs no net */
	bool online;   /* it takes memory */
	int64_t bytes; /* 0: not known */
	int seconds;   /* 0: not known */
} AheadSong;

typedef struct {
	bool fetches;
} Ahead;

/* Which of `songs`, those that come next, is to be fetched now; -1: the Wi-Fi can rest. `left_s`: what is left of the one that plays;
 * `memory`: how much they may take together. */
int Ahead_choose(Ahead* a, const AheadSong* songs, int count, int left_s, int64_t memory, bool awake);
/* For how long there is music without the net */
int Ahead_lasts(const AheadSong* songs, int count, int left_s);

#endif
