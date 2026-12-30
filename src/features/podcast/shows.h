#ifndef SHOWS_H
#define SHOWS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nxnet/job.h"

/* Everything that comes in episodes, wherever it is from: podcasts (RSS) and channels of YouTube. The
 * pages, the player and the list of what was begun know only what is here; another source is one more
 * kind in shows.c. For the UI's thread. */

typedef enum { SHOW_PODCAST,
			   SHOW_CHANNEL } ShowKind;

#define SHOW_ID 64
#define EPISODE_ID 128

typedef struct {
	ShowKind kind;
	char id[SHOW_ID];
	char title[256], by[128], about[400];
	int episodes, fresh;					/* fresh: new ones since they were looked at */
	char picture_url[512], latest[SHOW_ID]; /* latest: of a channel, its last film */
} Show;

typedef enum { EPISODE_AWAY,
			   EPISODE_WAITS,
			   EPISODE_COMES,
			   EPISODE_FAILED,
			   EPISODE_ON_CARD } EpisodePlace;

/* It says itself what it is, whichever list it stands in. */
typedef struct {
	ShowKind kind;
	char show[SHOW_ID], id[EPISODE_ID];
	char title[256], show_title[256];
	char address[512]; /* to play it from the net */
	char about[640];
	int seconds, progress; /* progress: seconds, -1: heard to its end */
	int64_t when;		   /* it came out; 0: not known */
	bool fresh, on_card;
} Episode;

void Shows_init(void);		   /* reads what is on the card, asks nobody; again costs nothing */
void Shows_quit(void);		   /* at the app's end */
void Shows_tick(void);		   /* every pass of a page */
void Shows_setDark(bool dark); /* the screen is off */
bool Shows_poll(void);		   /* true once: something is another now */

/* ---- what is followed */

int Shows_count(void);
bool Shows_get(int index, Show* show);
int Shows_find(ShowKind kind, const char* id); /* its index, or -1 */
void Shows_leave(int index);				   /* with what was downloaded of it */

/* Asks for new episodes; -1: of all. False: that goes on already, or there are none. */
bool Shows_refresh(int index);
bool Shows_isRefreshing(void);
typedef enum { REFRESH_NOTHING,
			   REFRESH_DONE,
			   REFRESH_NO_ANSWER } ShowsRefreshed;
ShowsRefreshed Shows_refreshed(void); /* once, when it has ended */
bool Shows_areOld(void);			  /* nobody has asked for some half a day */

/* ---- looking for others */

typedef struct {
	ShowKind kind;
	char id[SHOW_ID]; /* of a podcast: what Apple calls it */
	char title[256], by[128], feed[512], picture_url[512];
} FoundShow;

void Shows_look(const char* words); /* both sources at once; NULL: what is popular */
void Shows_stopLooking(void);
/* What has come up to now, podcasts first. *looking: more may come; *silent: nobody answered */
int Shows_found(const FoundShow** found, bool* looking, bool* silent);
int Shows_indexOf(const FoundShow* found); /* -1: it is not followed */
int Shows_follow(const FoundShow* found);  /* its index, or -1: *Shows_problem. Waits for a podcast's feed. */
const char* Shows_problem(void);

/* ---- episodes: read by a thread, for a show may have thousands */

typedef enum { EPISODES_OF_SHOW,
			   EPISODES_NEW,
			   EPISODES_KEPT } EpisodesOf;
typedef struct {
	EpisodesOf of;
	char show[SHOW_ID];
	Episode* items;
	int count;
} EpisodeList;
Job* Episodes_ask(EpisodesOf of, int show); /* Job_take gives an EpisodeList*, for Episodes_drop */
void Episodes_drop(void* list);

EpisodePlace Episode_place(const Episode* episode, int* percent);
bool Episode_file(const Episode* episode, char* path, size_t size); /* false: it is not on the card */
bool Episode_captions(const Episode* episode, char* path, size_t size);
int Episode_progress(const Episode* episode);
/* Any thread; `flush`: onto the card now */
void Episode_setProgress(const Episode* episode, int seconds, bool flush);
void Episode_heard(const Episode* episode); /* it is not new any more */
bool Episode_download(const Episode* episode);
void Episode_cancel(const Episode* episode);
void Episode_remove(const Episode* episode); /* its file */
/* What is on its way to the card, both sources together */
int Episodes_coming(Episode* items, int most);
/* The address and the rest of one that is only known by its ids */
bool Episode_complete(Episode* episode);

/* ---- what was begun, the last one first */

#define BEGUN_MOST 10
int Begun_count(void);
bool Begun_get(int index, Episode* episode);
void Begun_add(const Episode* episode);
void Begun_drop(const Episode* episode);

#endif
