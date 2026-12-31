#ifndef LOCAL_PLAY_H
#define LOCAL_PLAY_H

#include <stdbool.h>
#include <stddef.h>

#include "playback/playback_types.h"
#include "queue.h"
#include "resume.h"

/*
 * Songs, from the card or the net, one after the other: what the queue is made of, what comes next, and where it was.
 * The playback service does the playing on a thread of its own and asks here what it is to play; the pages ask here for
 * all else. There is one lock for both. While a song is being opened the service holds it, for up to some seconds with
 * one from the net: what a page asks for in every frame does not wait for it.
 */

/* ---- a new queue; it is heard at once, and the page is SongPage_run. False: nothing of it can be played. */
bool LocalPlay_folder(const char* folder, const char* song); /* NULL: from the first on */
bool LocalPlay_song(const char* path);						 /* with the others of its folder */
bool LocalPlay_playlist(const char* path, const QueueSong* songs, int count, int first);
bool LocalPlay_online(const char* path, int position_ms); /* core/online_song.h; what goes with it follows */
bool LocalPlay_goOn(const ResumePlace* place);
/* What to tell the user, once, after something could not be played; else NULL */
const char* LocalPlay_takeFailure(void);
void LocalPlay_noteFailure(void); /* a page closes because the sound has stopped: was that why? */
/* The queue is not wanted any more, and nothing plays. */
void LocalPlay_drop(void);

/* ---- what plays */
bool LocalPlay_isActive(void); /* also while it pauses, or is being opened */
void LocalPlay_path(char* path, size_t size);
void LocalPlay_next(void);
void LocalPlay_previous(void);
void LocalPlay_pauseOrPlay(void);
void LocalPlay_seek(int position_ms);
void LocalPlay_modes(bool* shuffle, bool* repeat);
void LocalPlay_setModes(bool shuffle, bool repeat);

/* ---- the queue; an index is one of all of it */
bool LocalPlay_hasQueue(void);
void LocalPlay_place(int* number, int* count); /* "3 / 12" */
/* Another one after every change of it, or of which one plays */
unsigned LocalPlay_stamp(void);
unsigned LocalPlay_revision(void); /* only of the queue itself; does not wait */
int LocalPlay_queue(QueueSong* songs, int most, int* now);
/* Only those that really come after this one, the next one first; with shuffle on as far as it has drawn them. */
int LocalPlay_comesNext(QueueSong* songs, int* index, int most);
/* The two that the skip buttons lead to; "": none. False: the lock is held, ask again. */
bool LocalPlay_around(char* previous, char* next, size_t size);
bool LocalPlay_playAt(int index);
void LocalPlay_removeAt(int index);
bool LocalPlay_addNext(const char* path, const char* name);
/* Songs like this one follow it, in place of what was to come. Already so: true */
bool LocalPlay_goesOnAlike(void);
void LocalPlay_goOnAlike(void);

/* ---- for the playback service, on its thread */
void LocalPlay_command(const PlaybackCommand* command);
void LocalPlay_tick(bool song_ended);
/* Songs of its queue are to be fetched now (core/ahead.h). Any thread */
bool LocalPlay_wantsNet(void);
/* Something else is going to play: the place in the song is written down. */
void LocalPlay_stop(void);

#endif
