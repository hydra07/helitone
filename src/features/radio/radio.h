#ifndef RADIO_H
#define RADIO_H

#include <stdbool.h>
#include <stddef.h>

/* One radio station from the net: MP3 or AAC that comes without an end (Shoutcast, Icecast), or in pieces (HLS). It is
 * received and decoded on a thread of its own, some seconds ahead of what is heard. How it goes is what the playback
 * service says; the rest is here. */

bool Radio_play(const char* url); /* at once; what becomes of it is seen later. The one before it ends */
void Radio_stop(void);
void Radio_free(void); /* it stops, and gives its memory back */

const char* Radio_url(void); /* the one that plays, or did last; "" */

/* What the station says */
typedef struct {
	char name[256];
	char title[256], artist[256]; /* of what it plays now */
	int kbps;					  /* 0: it does not say */
} RadioWords;
void Radio_words(RadioWords* words);
float Radio_ahead(void);	   /* 1: as much is there before it is heard as there can be */
const char* Radio_error(void); /* why it does not play; to be translated */

void Radio_tick(void); /* the playback service's thread, now and then: tells the service what has changed */

#endif
