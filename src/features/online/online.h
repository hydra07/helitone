#ifndef ONLINE_H
#define ONLINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "nxnet/job.h"
#include "queue.h"

/* Songs that are played from the net, without a file on the card. They come from YouTube; what else
 * is to be asked some day goes in here and nowhere else: the pages, the queue and the player only
 * know paths (core/online_song.h). */

void Online_init(void); /* before the first song */
void Online_quit(void); /* after the last one */

/* The rest of a queue: what goes with a song, which is told by its path or, one of the card, by its
 * name and singer. Asks beside whoever calls,
 * who comes again: 0: nothing yet; -1: there is nothing more. For the service's thread. */
int Online_more(const char* song, QueueSong* tracks, int most);
/* It is the next one. ONLINE_READY: it could begin without anybody waiting for the net; ONLINE_GONE: it
 * never will, and need not stay in a queue. */
typedef enum { ONLINE_COMING,
			   ONLINE_READY,
			   ONLINE_GONE } OnlineReady;
OnlineReady Online_prepare(const char* path);
bool Online_isWhole(const char* path);	/* all of it is here: it needs no net any more */
FILE* Online_openWhole(const char* id); /* out of memory, if it is; NULL */

typedef enum {
	ONLINE_SONGS,	  /* as they were published */
	ONLINE_OTHERS,	  /* what else there is to hear: played live or by others, an hour of songs in one */
	ONLINE_LIKE_THIS, /* what goes with a song */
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
void Online_drop(void* answer);
void Online_track(const OnlineItem* item, QueueSong* track); /* as a queue has it */

/* What was played, the last one first. For the UI's thread. */
int Online_recent(const OnlineItem** items);
void Online_played(const OnlineItem* item);
void Online_forgetRecent(void);
void Online_keepRecent(void); /* onto the card, if it is not there as it is */

/* A picture of the song, small enough for a row */
void Online_picture(const char* id, char* file, size_t file_size, char* url, size_t url_size);

#endif
