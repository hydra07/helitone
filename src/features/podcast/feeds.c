#include "feeds.h"

#include <pthread.h>
#include <time.h>

#include "platform/platform.h"
#include "feed_downloads.h"
#include "folder.h"
#include "nxui/app/ui_language.h"
#include "record.h"

#define FEEDS_FILE FEEDS_FOLDER "/subscriptions.json"
#define PROGRESS_FILE FEEDS_FOLDER "/progress.json"
#define FILES_FOLDER CARD_PATH "/Podcasts"
#define PROGRESS_MOST 500
#define FEED_BYTES (5 << 20) /* the newest episodes stand first in a longer one */

static const RecordField feed_fields[] = {
	RECORD_FIELD("feed_id", RECORD_TEXT, Feed, id), RECORD_FIELD("itunes_id", RECORD_TEXT, Feed, apple), RECORD_FIELD("feed_url", RECORD_TEXT, Feed, url),
	RECORD_FIELD("title", RECORD_TEXT, Feed, title), RECORD_FIELD("author", RECORD_TEXT, Feed, by), RECORD_FIELD("description", RECORD_TEXT, Feed, about),
	RECORD_FIELD("artwork_url", RECORD_TEXT, Feed, picture), RECORD_FIELD("episode_count", RECORD_INT, Feed, episodes),
	RECORD_FIELD("new_episode_count", RECORD_INT, Feed, fresh), RECORD_FIELD("last_updated", RECORD_TIME, Feed, asked_at)};
static const RecordType feed_type = RECORD_TYPE(Feed, feed_fields);

static const RecordField episode_fields[] = {
	RECORD_FIELD("guid", RECORD_TEXT, FeedEpisode, is.id), RECORD_FIELD("title", RECORD_TEXT, FeedEpisode, is.title), RECORD_FIELD("url", RECORD_TEXT, FeedEpisode, is.url),
	RECORD_FIELD("description", RECORD_TEXT, FeedEpisode, is.about), RECORD_FIELD("duration", RECORD_INT, FeedEpisode, is.seconds),
	RECORD_FIELD("pub_date", RECORD_TIME, FeedEpisode, is.when), RECORD_FIELD("progress", RECORD_INT, FeedEpisode, heard), RECORD_FIELD("is_new", RECORD_BOOL, FeedEpisode, fresh)};
static const RecordType episode_type = RECORD_TYPE(FeedEpisode, episode_fields);

typedef struct {
	char url[512], episode[128];
	int seconds;
} Progress;
static const RecordField progress_fields[] = {RECORD_FIELD("feed_url", RECORD_TEXT, Progress, url), RECORD_FIELD("guid", RECORD_TEXT, Progress, episode), RECORD_FIELD("position", RECORD_INT, Progress, seconds)};
static const RecordType progress_type = RECORD_TYPE(Progress, progress_fields);

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; /* for all of these; never held while the net is asked */
static Feed feeds[FEEDS_MOST];
static int feed_count;
static Progress progress[PROGRESS_MOST];
static int progress_count;
static bool is_open;
static const char* problem = "";

// ------------------------------------------------------------------ on the card

void Feeds_folder(const char* id, char* path, size_t size) {
	snprintf(path, size, FEEDS_FOLDER "/%s", id);
}

/* A name as a file may have it on a card that is read by other systems too, and never one that means a folder */
static void as_file(const char* name, char* out, size_t size) {
	snprintf(out, size, "%s", name);
	for (char* c = out; (c = strpbrk(c, "/\\:*?\"<>|'`$!&;(){}[]#~")); c++)
		*c = '_';
	if (!out[0] || strcmp(out, ".") == 0 || strcmp(out, "..") == 0)
		snprintf(out, size, "_");
}

void Feeds_file(const char* show_title, const char* title, char* path, size_t size) {
	char show[256], episode[256];
	as_file(show_title, show, sizeof(show));
	as_file(title, episode, sizeof(episode));
	snprintf(path, size, FILES_FOLDER "/%s/%s.mp3", show, episode);
}

static void write_feeds(void) {
	Feed* copy = malloc(sizeof(feeds));
	pthread_mutex_lock(&lock);
	const int count = copy ? feed_count : 0;
	if (count)
		memcpy(copy, feeds, sizeof(feeds[0]) * (size_t)count);
	pthread_mutex_unlock(&lock);
	if (copy)
		(void)Record_write(FEEDS_FILE, &feed_type, copy, count, true);
	free(copy);
}

void Feeds_open(void) {
	if (is_open)
		return;
	Folder_make(FEEDS_FOLDER);
	Folder_make(FILES_FOLDER);
	pthread_mutex_lock(&lock);
	feed_count = Record_read(FEEDS_FILE, &feed_type, feeds, FEEDS_MOST);
	progress_count = Record_read(PROGRESS_FILE, &progress_type, progress, PROGRESS_MOST);
	pthread_mutex_unlock(&lock);
	is_open = true;
}

void Feeds_close(void) {
	if (!is_open)
		return;
	write_feeds();
	Feeds_writeProgress();
	is_open = false;
}

// ------------------------------------------------------------------ which ones

int Feeds_count(void) {
	pthread_mutex_lock(&lock);
	const int count = feed_count;
	pthread_mutex_unlock(&lock);
	return count;
}

bool Feeds_get(int index, Feed* feed) {
	pthread_mutex_lock(&lock);
	const bool there = index >= 0 && index < feed_count;
	if (there)
		*feed = feeds[index];
	pthread_mutex_unlock(&lock);
	return there;
}

/* Under the lock */
static int find(const char* id, const char* apple, const char* url) {
	for (int i = 0; i < feed_count; i++)
		if ((id[0] && strcmp(feeds[i].id, id) == 0) || (apple[0] && strcmp(feeds[i].apple, apple) == 0) || (url[0] && strcmp(feeds[i].url, url) == 0))
			return i;
	return -1;
}

int Feeds_find(const char* id) {
	pthread_mutex_lock(&lock);
	const int index = find(id, "", "");
	pthread_mutex_unlock(&lock);
	return index;
}

int Feeds_findBy(const char* apple, const char* url) {
	pthread_mutex_lock(&lock);
	const int index = find("", apple, url);
	pthread_mutex_unlock(&lock);
	return index;
}

void Feeds_heard(const char* id) {
	pthread_mutex_lock(&lock);
	const int index = find(id, "", "");
	if (index >= 0 && feeds[index].fresh > 0)
		feeds[index].fresh--;
	pthread_mutex_unlock(&lock);
}

// ------------------------------------------------------------------ their episodes

static void episodes_file(const char* id, char* path, size_t size) {
	snprintf(path, size, FEEDS_FOLDER "/%s/episodes.json", id);
}

int Feeds_episodes(const Feed* feed, FeedEpisode* episodes, int most) {
	char path[300];
	episodes_file(feed->id, path, sizeof(path));
	const int count = Record_read(path, &episode_type, episodes, most);
	for (int i = 0; i < count; i++) {
		const int heard = Feeds_progress(feed->url, episodes[i].is.id);
		episodes[i].heard = heard ? heard : episodes[i].heard;
		episodes[i].fresh &= !episodes[i].heard;
	}
	return count;
}

/* What the feed has now, with what is known of each from before. How many are fresh */
static int join_episodes(const Feed* feed, const PodcastEpisode* now, int count, FeedEpisode* out) {
	FeedEpisode* before = malloc(sizeof(*before) * FEED_EPISODES_MOST);
	const int known = before ? Feeds_episodes(feed, before, FEED_EPISODES_MOST) : 0;
	int fresh = 0;
	for (int i = 0; i < count; i++) {
		int same = 0;
		while (same < known && strcmp(before[same].is.id, now[i].id) != 0)
			same++;
		out[i] = (FeedEpisode){.is = now[i], .fresh = known > 0}; /* the first time nothing is new */
		if (same < known) {
			out[i].heard = before[same].heard;
			out[i].fresh = before[same].fresh;
		}
		fresh += out[i].fresh;
	}
	free(before);
	return fresh;
}

/* A feed from the net into `feed` and its file. The rest of `feed` is known before. */
static bool take_feed(Feed* feed, volatile bool* should_stop) {
	char path[300];
	PodcastFeed* now = malloc(sizeof(*now));
	PodcastEpisode* came = malloc(sizeof(*came) * FEED_EPISODES_MOST);
	FeedEpisode* episodes = malloc(sizeof(*episodes) * FEED_EPISODES_MOST);
	const int count = now && came && episodes ? Podcast_fetch(feed->url, FEED_BYTES, now, came, FEED_EPISODES_MOST, should_stop) : -1;
	if (count >= 0) {
		snprintf(feed->title, sizeof(feed->title), "%s", now->title);
		snprintf(feed->by, sizeof(feed->by), "%s", now->author);
		snprintf(feed->about, sizeof(feed->about), "%s", now->about);
		if (!feed->picture[0]) /* Apple's are all of one size */
			snprintf(feed->picture, sizeof(feed->picture), "%s", now->picture);
		feed->episodes = count;
		feed->fresh = join_episodes(feed, came, count, episodes);
		feed->asked_at = time(NULL);
		Feeds_folder(feed->id, path, sizeof(path));
		Folder_make(path);
		episodes_file(feed->id, path, sizeof(path));
		(void)Record_write(path, &episode_type, episodes, count, false);
	}
	free(now);
	free(came);
	free(episodes);
	return count >= 0;
}

bool Feeds_refresh(const char* id, volatile bool* should_stop) {
	Feed feed;
	if (!Feeds_get(Feeds_find(id), &feed) || !take_feed(&feed, should_stop))
		return false;
	char path[300];
	pthread_mutex_lock(&lock);
	const int index = find(id, "", ""); /* it may have another place now, or have been left */
	if (index >= 0)
		feeds[index] = feed;
	pthread_mutex_unlock(&lock);
	if (index < 0) {
		Feeds_folder(id, path, sizeof(path));
		(void)Folder_remove(path);
		return false;
	}
	write_feeds();
	return true;
}

// ------------------------------------------------------------------ to follow one, and to leave it

const char* Feeds_problem(void) {
	return problem;
}

static int failed(const char* why) {
	problem = why;
	return -1;
}

/* Where Apple does not know it: two sums of its address */
static void id_of(const char* url, char* id, size_t size) {
	uint32_t sums[2] = {5381, 0};
	for (const unsigned char* c = (const unsigned char*)url; *c; c++) {
		sums[0] = sums[0] * 33 + *c;
		sums[1] = sums[1] * 31 + *c;
	}
	snprintf(id, size, "%08x%08x", sums[0], sums[1]);
}

int Feeds_follow(const char* apple, const char* url, volatile bool* should_stop) {
	Feed feed = {.episodes = 0};
	int index = Feeds_findBy(apple, url);
	if (index >= 0)
		return index;
	if (Feeds_count() == FEEDS_MOST)
		return failed(N_("There is no room for another podcast"));
	snprintf(feed.apple, sizeof(feed.apple), "%s", apple);
	snprintf(feed.url, sizeof(feed.url), "%s", url);
	if (apple[0]) {
		PodcastFound found;
		if (Podcast_lookUp(apple, &found, should_stop)) {
			snprintf(feed.url, sizeof(feed.url), "%s", found.feed);
			snprintf(feed.picture, sizeof(feed.picture), "%s", found.picture);
		} else if (!url[0])
			return failed(N_("The podcast was not found"));
	}
	index = Feeds_findBy("", feed.url); /* by its address, before Apple's number for it was known */
	if (index >= 0)
		return index;
	if (apple[0])
		snprintf(feed.id, sizeof(feed.id), "%s", apple);
	else
		id_of(feed.url, feed.id, sizeof(feed.id));
	if (!take_feed(&feed, should_stop))
		return failed(N_("The podcast does not answer"));
	pthread_mutex_lock(&lock);
	index = feed_count < FEEDS_MOST ? feed_count++ : -1;
	if (index >= 0)
		feeds[index] = feed;
	pthread_mutex_unlock(&lock);
	write_feeds();
	return index;
}

void Feeds_leave(const char* id) {
	char path[800];
	Feed feed;
	pthread_mutex_lock(&lock);
	const int index = find(id, "", "");
	if (index >= 0) {
		feed = feeds[index];
		memmove(&feeds[index], &feeds[index + 1], sizeof(feeds[0]) * (size_t)(--feed_count - index));
	}
	pthread_mutex_unlock(&lock);
	if (index < 0)
		return;
	FeedDownloads_cancelAll(feed.url);
	Feeds_file(feed.title, "x", path, sizeof(path));
	*strrchr(path, '/') = '\0';
	(void)Folder_remove(path);
	Feeds_folder(feed.id, path, sizeof(path));
	(void)Folder_remove(path);
	write_feeds();
}

// ------------------------------------------------------------------ how far they were heard

static int progress_at(const char* url, const char* episode) {
	for (int i = 0; i < progress_count; i++)
		if (strcmp(progress[i].episode, episode) == 0 && strcmp(progress[i].url, url) == 0)
			return i;
	return -1;
}

int Feeds_progress(const char* url, const char* episode) {
	pthread_mutex_lock(&lock);
	const int at = progress_at(url, episode), seconds = at < 0 ? 0 : progress[at].seconds;
	pthread_mutex_unlock(&lock);
	return seconds;
}

void Feeds_setProgress(const char* url, const char* episode, int seconds) {
	pthread_mutex_lock(&lock);
	int at = progress_at(url, episode);
	if (at < 0 && progress_count == PROGRESS_MOST) /* the oldest one goes */
		memmove(progress, progress + 1, sizeof(progress[0]) * (size_t)--progress_count);
	if (at < 0) {
		at = progress_count++;
		snprintf(progress[at].url, sizeof(progress[at].url), "%s", url);
		snprintf(progress[at].episode, sizeof(progress[at].episode), "%s", episode);
	}
	progress[at].seconds = seconds;
	pthread_mutex_unlock(&lock);
}

void Feeds_writeProgress(void) {
	Progress* copy = malloc(sizeof(progress));
	pthread_mutex_lock(&lock);
	const int count = copy ? progress_count : 0;
	if (count)
		memcpy(copy, progress, sizeof(progress[0]) * (size_t)count);
	pthread_mutex_unlock(&lock);
	if (copy)
		(void)Record_write(PROGRESS_FILE, &progress_type, copy, count, false);
	free(copy);
}
