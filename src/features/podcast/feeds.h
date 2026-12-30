#ifndef FEEDS_H
#define FEEDS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nxapi/podcast.h"

/* The podcasts the user follows, on the card: which ones, the episodes of each as its feed had them last, and how far
 * each episode was heard. From any thread; what asks the net waits for it. */
#define FEEDS_MOST 50
#define FEED_EPISODES_MOST 2000
#define FEEDS_FOLDER APP_DATA "/podcast"

typedef struct {
	char id[32];	/* its folder's name: Apple's number for it, or made of its address */
	char apple[32]; /* "": not known */
	char url[512];
	char title[256], by[128];
	char about[1024];
	char picture[512]; /* its address */
	int episodes, fresh;
	int64_t asked_at;
} Feed;

typedef struct {
	PodcastEpisode is;
	int heard;	/* seconds; -1: to its end */
	bool fresh; /* it came after the first time, and nobody has heard any of it */
} FeedEpisode;

void Feeds_open(void);
void Feeds_close(void); /* what has changed is written down */

int Feeds_count(void);
bool Feeds_get(int index, Feed* feed);
int Feeds_find(const char* id);										   /* -1: it is not followed */
int Feeds_findBy(const char* apple, const char* url);				   /* either of them may be "" */
void Feeds_folder(const char* id, char* path, size_t size);			   /* its picture is there too, artwork.jpg */
int Feeds_episodes(const Feed* feed, FeedEpisode* episodes, int most); /* as its feed has them */

/* Which one it is now, also if it was followed already. -1: Feeds_problem says why */
int Feeds_follow(const char* apple, const char* url, volatile bool* should_stop);
const char* Feeds_problem(void);
/* With all that is on the card of it */
void Feeds_leave(const char* id);
bool Feeds_refresh(const char* id, volatile bool* should_stop); /* false: no answer */
void Feeds_heard(const char* id);								/* one of the fresh ones is not any more */

int Feeds_progress(const char* url, const char* episode); /* 0: not begun */
void Feeds_setProgress(const char* url, const char* episode, int seconds);
void Feeds_writeProgress(void);

/* Where an episode is on the card, whether it is there or not */
void Feeds_file(const char* show_title, const char* title, char* path, size_t size);

#endif
