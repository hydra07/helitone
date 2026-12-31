#ifndef ONLINE_H
#define ONLINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "nxnet/job.h"
#include "queue.h"

/* Songs that are played from the net, without a file on the card. They come from YouTube and from SoundCloud, and one that YouTube does
 * not give is looked for over there. What else is to be asked some day goes in here and nowhere else: the pages, the queue and the player
 * only know paths (core/online_song.h). */

void Online_init(void); /* before the first song */
void Online_quit(void); /* after the last one */

/* It is the next one. ONLINE_READY: it could begin without anybody waiting for the net; ONLINE_GONE: it
 * never will, and need not stay in a queue. */
typedef enum { ONLINE_COMING,
			   ONLINE_READY,
			   ONLINE_GONE,
			   ONLINE_SILENT /* nobody has answered: later it may be there. Asked for again by Online_again */ } OnlineReady;
OnlineReady Online_prepare(const char* path);
OnlineReady Online_again(const char* path);
size_t Online_memory(void);				 /* for all that wait together */
int64_t Online_sizeOf(const char* path); /* in bytes, 0: not known yet */
bool Online_isWhole(const char* path);	 /* all of it is here: it needs no net any more */
/* It broke off in its middle, and that is all there will be of it. Then it is fetched anew, for whoever opens it now. */
bool Online_breaksOff(const char* path);
FILE* Online_openWhole(const char* id); /* out of memory, if it is; NULL */
/* From beginning to end, as SoundCloud has it: its own ones, and one that YouTube does not give. What is in memory is not fetched again. */
FILE* Online_openToKeep(const char* id, volatile bool* should_stop);
int64_t Online_sizeOfId(const char* id);					 /* as Online_sizeOf */
bool Online_pathOf(const char* id, char* path, size_t size); /* false: nobody remembers it */

typedef enum {
	ONLINE_SONGS,	  /* as they were published */
	ONLINE_OTHERS,	  /* what else there is to hear: played live or by others, an hour of songs in one */
	ONLINE_LIKE_THIS, /* what goes with a song: from where that one is */
	ONLINE_CLOUD,	  /* what SoundCloud has */
} OnlineWhat;

typedef struct {
	char path[512];
	char title[200], singer[128];
	int seconds; /* 0: not known */
} OnlineItem;

typedef struct {
	OnlineWhat what;
	char words[256]; /* or, for ONLINE_LIKE_THIS, the song's path; its name will do */
	bool answered;	 /* false: nobody did */
	OnlineItem* items;
	int count;
} OnlineAnswer;

/* Job_take gives an OnlineAnswer*, to be let go of with Online_drop. */
Job* Online_ask(OnlineWhat what, const char* words);
OnlineAnswer* Online_answer(OnlineWhat what, const char* words, volatile bool* stop); /* the same, and waits for it */
void Online_drop(void* answer);
void Online_track(const OnlineItem* item, QueueSong* track); /* as a queue has it */

/* What was played, the last one first. For the UI's thread. */
int Online_recent(const OnlineItem** items);
void Online_played(const OnlineItem* item);
void Online_forgetRecent(void);
void Online_keepRecent(void); /* onto the card, if it is not there as it is */

/* A picture of the song by its path, small enough for a row; `url` "": it has none */
void Online_picture(const char* path, char* file, size_t file_size, char* url, size_t url_size);
/* The same large; and by the id alone, for as long as somebody remembers the song */
void Online_cover(const char* path, char* file, size_t file_size, char* url, size_t url_size);
void Online_pictureOf(const char* id, char* file, size_t file_size, char* url, size_t url_size);

#endif
