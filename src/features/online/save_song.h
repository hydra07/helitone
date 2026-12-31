#ifndef SAVE_SONG_H
#define SAVE_SONG_H

#include <stdbool.h>

/* What YouTube or SoundCloud has under `id` onto the card: the same file as it is played from the net, with one table of its
 * frames, its name, its singer and its picture. Of a song that was just played nothing is fetched but the
 * picture: it is in memory still. */
typedef struct {
	const char* id;
	const char* path;				 /* "....m4a"; not there before all of it is */
	const char *captions, *language; /* an .srt for what is said in it, if there is something: rather in this language.
								 * NULL: none */
	volatile int* percent;			 /* how much of it is there; NULL: nobody wants to know */
	volatile bool* should_stop;		 /* what came of a long one stays then, and the next time goes on from there */
} SaveSong;

/* On a thread that has time. False: stopped, or it cannot be had this way (yt-dlp knows more of them). What waits for
 * the next time is `path`.raw and `path`.raw.part. */
bool SaveSong_run(const SaveSong* job);

#endif
