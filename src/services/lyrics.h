#ifndef __LYRICS_H__
#define __LYRICS_H__

#include <stdbool.h>
#include <stdint.h>

#include "nxapi/lrc.h"		/* LyricLine */
#include "nxav/song_join.h" /* SungSpan */

typedef enum {
	LYRICS_NONE = 0,  // None found (or none asked for)
	LYRICS_SEARCHING, // Being looked for
	LYRICS_TIMED,
	LYRICS_PLAIN, // Found without times: the lines' own are a guess
	LYRICS_INSTRUMENTAL
} LyricsState;

/* In the dark nothing is asked of the net any more. What is there stays; what is not is looked for again when the first
 * page after it asks. */
void Lyrics_setDark(bool dark);

/* The words of what plays, in the background: from a file beside the song (.lrc), out of its tags, from what was kept,
 * and then from the net (LRCLIB). `path` may be NULL. Asking again for the same song costs nothing. False: not now, it
 * is dark. */
bool Lyrics_find(const char* path, const char* artist, const char* title, int seconds);
/* The song at `path` is next, and its tags are not known yet: what another one had goes. */
void Lyrics_expect(const char* path);
LyricsState Lyrics_getState(void);

/* For who joins two songs: looks up when somebody sings in the song at `path`, in the background and once, from
 * what is on the card; with the screen on from LRCLIB too, and then it is there when the song begins. */
void Lyrics_prepare(const char* path, int duration_sec);
/* What is known of it by now (a SungFinder); never waits for the card or the net. */
int Lyrics_sung(const char* path, double from, double to, SungSpan* spans, int most);

/* Of a film: its captions out of a file (.srt). False: there are none in it. */
bool Lyrics_ofFilm(const char* file);
void Lyrics_clear(void);

/* What is there now; the lines are copied, for a thread may put others in their place. */
uint64_t Lyrics_getVersion(void); /* another one with every change */
int Lyrics_getLineCount(void);
bool Lyrics_getLine(int index, LyricLine* line);

#define LYRICS_FOLDER CARD_PATH "/.cache/lyrics" /* what was found on the net */

#endif
