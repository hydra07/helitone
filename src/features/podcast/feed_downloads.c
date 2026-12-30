#include "feed_downloads.h"

#include <pthread.h>
#include <sys/statvfs.h>
#include <time.h>

#include "platform/platform.h"
#include "feeds.h"
#include "folder.h"
#include "page.h"
#include "news.h"
#include "nxnet/net_save.h"
#include "nxui/app/ui_language.h"
#include "record.h"

#define FILE_OF_THEM FEEDS_FOLDER "/downloads.json"
#define FREE_LEAST (50ull << 20)
#define TRIES 3
#define TRY_AGAIN_MS 2000 /* and twice that after the second time */

static const RecordField fields[] = {
	RECORD_FIELD("feed_url", RECORD_TEXT, FeedDownload, feed), RECORD_FIELD("feed_title", RECORD_TEXT, FeedDownload, show_title),
	RECORD_FIELD("episode_guid", RECORD_TEXT, FeedDownload, id), RECORD_FIELD("episode_title", RECORD_TEXT, FeedDownload, title),
	RECORD_FIELD("url", RECORD_TEXT, FeedDownload, url), RECORD_FIELD("status", RECORD_INT, FeedDownload, state)};
static const RecordType type = RECORD_TYPE(FeedDownload, fields);

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t woken = PTHREAD_COND_INITIALIZER;
static FeedDownload queue[FEED_DOWNLOADS_MOST];
static int count;
static struct {
	pthread_t thread;
	bool runs;	/* there is a thread to be joined */
	bool works; /* and it is not done yet */
	bool dark, ends;
	volatile bool stops; /* the one that comes is not to go on */
	volatile int percent;
	unsigned changes;
} state;

/* Under the lock */
static int find(const char* feed, const char* id) {
	for (int i = 0; i < count; i++)
		if (strcmp(queue[i].id, id) == 0 && strcmp(queue[i].feed, feed) == 0)
			return i;
	return -1;
}

static void take_out(int at) {
	memmove(&queue[at], &queue[at + 1], sizeof(queue[0]) * (size_t)(--count - at));
	state.changes++;
}

static void write_down(void) {
	FeedDownload* copy = malloc(sizeof(queue));
	pthread_mutex_lock(&lock);
	const int number = copy ? count : 0;
	if (number)
		memcpy(copy, queue, sizeof(queue[0]) * (size_t)number);
	pthread_mutex_unlock(&lock);
	for (int i = 0; i < number; i++)
		copy[i].state = copy[i].state == FEED_DOWNLOAD_FAILED ? FEED_DOWNLOAD_FAILED : FEED_DOWNLOAD_WAITS;
	if (copy)
		(void)Record_write(FILE_OF_THEM, &type, copy, number, false);
	free(copy);
}

// ------------------------------------------------------------------ on the thread

/* So long, or until somebody wants it to stop: false then */
static bool rest(int ms) {
	struct timespec until;
	clock_gettime(CLOCK_REALTIME, &until);
	until.tv_sec += ms / 1000;
	pthread_mutex_lock(&lock);
	while (!state.stops && pthread_cond_timedwait(&woken, &lock, &until) == 0) {
	}
	const bool goes_on = !state.stops;
	pthread_mutex_unlock(&lock);
	return goes_on;
}

typedef enum { SAVED,
			   NOT_SAVED,
			   STOPPED,
			   NO_NET } Outcome;

static Outcome save(const FeedDownload* episode, const char* path) {
	char folder[800];
	struct statvfs card;
	volatile int speed, left;
	bool online = true;
	Folder_above(path, folder, sizeof(folder));
	Folder_make(folder);
	if (statvfs(folder, &card) == 0 && (unsigned long long)card.f_bavail * card.f_frsize < FREE_LEAST)
		return NOT_SAVED;
	for (int i = 1; i <= TRIES; i++) {
		online = State_isOnline();
		if (online && NetSave_file(episode->url, path, &state.percent, &speed, &left, &state.stops) > 0)
			return SAVED;
		if (state.stops || (i < TRIES && !rest(TRY_AGAIN_MS * i)))
			return STOPPED;
	}
	return online ? NOT_SAVED : NO_NET;
}

/* The next one that waits; it comes now. False: there is none, or it is not the time for it. */
static bool next_one(FeedDownload* episode) {
	int at = 0;
	pthread_mutex_lock(&lock);
	while (at < count && queue[at].state != FEED_DOWNLOAD_WAITS)
		at++;
	const bool there = at < count && !state.dark && !state.ends;
	if (there) {
		queue[at].state = FEED_DOWNLOAD_COMES;
		*episode = queue[at];
		state.stops = false;
		state.percent = 0;
		state.changes++;
	} else
		state.works = false; /* what is added from now on needs another thread */
	pthread_mutex_unlock(&lock);
	return there;
}

static void* run(void* unused) {
	FeedDownload episode;
	char path[800];
	bool goes_on = true;
	(void)unused;
	Thread_inBackground();
	Awake_hold(true);
	while (goes_on && next_one(&episode)) {
		Feeds_file(episode.show_title, episode.title, path, sizeof(path));
		const Outcome outcome = save(&episode, path);
		pthread_mutex_lock(&lock);
		const int at = find(episode.feed, episode.id); /* the queue may be another one by now */
		if (at >= 0 && outcome == SAVED)
			take_out(at);
		else if (at >= 0)
			queue[at].state = outcome == NOT_SAVED ? FEED_DOWNLOAD_FAILED : FEED_DOWNLOAD_WAITS;
		state.changes++;
		goes_on = outcome != NO_NET; /* the others would fare no better: all of them wait for the user */
		if (!goes_on)
			state.works = false;
		pthread_mutex_unlock(&lock);
		if (at < 0 && outcome == SAVED)
			(void)Folder_remove(path);
		else if (at < 0 || outcome == NOT_SAVED)
			NetSave_forget(path);
		else if (outcome == SAVED)
			News_tell(N_("Saved: %s"), episode.title);
		if (at >= 0 && (outcome == NOT_SAVED || outcome == NO_NET))
			News_notDownloaded(episode.title, CARD_PATH "/Podcasts");
		write_down();
	}
	Awake_hold(false);
	return NULL;
}

static void begin(void) {
	pthread_mutex_lock(&lock);
	const bool wanted = count > 0 && !state.works && !state.dark && !state.ends, before = state.runs;
	if (wanted)
		state.works = true;
	pthread_mutex_unlock(&lock);
	if (!wanted)
		return;
	if (before)
		pthread_join(state.thread, NULL); /* it has nothing left to do */
	state.runs = pthread_create(&state.thread, NULL, run, NULL) == 0;
	if (!state.runs)
		state.works = false;
}

static void stop_this_one(void) { /* under the lock */
	state.stops = true;
	pthread_cond_broadcast(&woken);
}

// ------------------------------------------------------------------ for the pages, all on one thread

void FeedDownloads_open(void) {
	pthread_mutex_lock(&lock);
	count = Record_read(FILE_OF_THEM, &type, queue, FEED_DOWNLOADS_MOST);
	for (int i = 0; i < count; i++)
		queue[i].state = queue[i].state == FEED_DOWNLOAD_FAILED ? FEED_DOWNLOAD_FAILED : FEED_DOWNLOAD_WAITS;
	state.ends = false;
	pthread_mutex_unlock(&lock);
}

void FeedDownloads_close(void) {
	pthread_mutex_lock(&lock);
	state.ends = true;
	stop_this_one();
	pthread_mutex_unlock(&lock);
	if (state.runs)
		pthread_join(state.thread, NULL);
	state.runs = false;
}

void FeedDownloads_setDark(bool dark) {
	pthread_mutex_lock(&lock);
	const bool rested = state.dark && state.changes; /* it is only gone on with what was begun this time */
	state.dark = dark;
	if (dark && state.works)
		stop_this_one();
	pthread_mutex_unlock(&lock);
	if (!dark && rested)
		begin();
}

bool FeedDownloads_add(const FeedDownload* episode) {
	pthread_mutex_lock(&lock);
	int at = find(episode->feed, episode->id);
	if (at < 0 && count < FEED_DOWNLOADS_MOST) {
		at = count++;
		queue[at] = *episode;
		queue[at].state = FEED_DOWNLOAD_WAITS;
	} else if (at >= 0 && queue[at].state == FEED_DOWNLOAD_FAILED)
		queue[at].state = FEED_DOWNLOAD_WAITS;
	state.changes++;
	pthread_mutex_unlock(&lock);
	if (at >= 0) {
		write_down();
		begin();
	}
	return at >= 0;
}

/* NULL: all of the podcast */
static void cancel(const char* feed, const char* id) {
	char path[800];
	pthread_mutex_lock(&lock);
	for (int i = count - 1; i >= 0; i--) {
		if (strcmp(queue[i].feed, feed) != 0 || (id && strcmp(queue[i].id, id) != 0))
			continue;
		if (queue[i].state == FEED_DOWNLOAD_COMES) {
			stop_this_one(); /* the thread throws away what there is of it */
		} else {
			Feeds_file(queue[i].show_title, queue[i].title, path, sizeof(path));
			NetSave_forget(path);
		}
		take_out(i);
	}
	pthread_mutex_unlock(&lock);
	write_down();
}

void FeedDownloads_cancel(const char* feed, const char* id) {
	cancel(feed, id);
}

void FeedDownloads_cancelAll(const char* feed) {
	cancel(feed, NULL);
}

FeedDownloadState FeedDownloads_state(const char* feed, const char* id, int* percent) {
	pthread_mutex_lock(&lock);
	const int at = find(feed, id);
	const FeedDownloadState now = at < 0 ? FEED_DOWNLOAD_NONE : (FeedDownloadState)queue[at].state;
	*percent = now == FEED_DOWNLOAD_COMES ? state.percent : 0;
	pthread_mutex_unlock(&lock);
	return now;
}

int FeedDownloads_all(FeedDownload* episodes, int most) {
	pthread_mutex_lock(&lock);
	const int number = count < most ? count : most;
	if (number)
		memcpy(episodes, queue, sizeof(queue[0]) * (size_t)number);
	pthread_mutex_unlock(&lock);
	return number;
}

unsigned FeedDownloads_stamp(void) {
	pthread_mutex_lock(&lock);
	const unsigned stamp = state.changes * 128u + (unsigned)(state.works ? state.percent : 0);
	pthread_mutex_unlock(&lock);
	return stamp;
}
