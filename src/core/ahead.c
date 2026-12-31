#include "ahead.h"

#define USUAL_S 230			 /* a song */
#define BYTES_A_SECOND 16200 /* AAC with 128 kbit/s, as they come */

static int64_t bytes_of(const AheadSong* s) {
	return s->bytes > 0 ? s->bytes : (int64_t)(s->seconds > 0 ? s->seconds : USUAL_S) * BYTES_A_SECOND;
}

static int seconds_of(const AheadSong* s) {
	return s->seconds > 0 ? s->seconds : s->bytes > 0 ? (int)(s->bytes / BYTES_A_SECOND)
													  : USUAL_S;
}

int Ahead_lasts(const AheadSong* songs, int count, int left_s) {
	for (int i = 0; i < count && songs[i].here; i++)
		left_s += seconds_of(&songs[i]);
	return left_s;
}

int Ahead_choose(Ahead* a, const AheadSong* songs, int count, int left_s, int64_t memory, bool awake) {
	const int lasts = Ahead_lasts(songs, count, left_s);
	int64_t taken = 0;
	int missing = 0;
	for (; missing < count && songs[missing].here; missing++)
		taken += songs[missing].online ? bytes_of(&songs[missing]) : 0;
	const bool full = missing == count || lasts >= AHEAD_FULL_S || (missing > 0 && taken + bytes_of(&songs[missing]) > memory);
	a->fetches = !full && (a->fetches || lasts < AHEAD_LOW_S || (awake && lasts < AHEAD_WORTH_S));
	return a->fetches ? missing : -1;
}
