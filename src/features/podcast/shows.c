#include "shows.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "platform/platform.h"
#include "online_song.h"
#include "feed_downloads.h"
#include "feeds.h"
#include "record.h"
#include "youtube_podcast.h"
#include "nxui/app/ui_language.h"

#define NEW_MOST 80
#define NEW_DAYS 45
#define OLD_S (12 * 3600)
#define DAY 86400

static bool changed;

// ------------------------------------------------------------------ what is followed

int Shows_count(void) {
	return Feeds_count() + YTP_getSubscriptionCount();
}

static void of_feed(const Feed* feed, Show* show) {
	memset(show, 0, sizeof(*show));
	show->kind = SHOW_PODCAST;
	snprintf(show->id, sizeof(show->id), "%s", feed->id);
	snprintf(show->title, sizeof(show->title), "%s", feed->title);
	snprintf(show->by, sizeof(show->by), "%s", feed->by);
	snprintf(show->about, sizeof(show->about), "%s", feed->about);
	show->about[strcspn(show->about, "\r\n")] = '\0'; /* often it is a page of its own */
	snprintf(show->picture_url, sizeof(show->picture_url), "%s", feed->picture);
	show->episodes = feed->episodes;
	show->fresh = feed->fresh;
}

static void of_channel(const YTPChannel* channel, Show* show) {
	memset(show, 0, sizeof(*show));
	show->kind = SHOW_CHANNEL;
	snprintf(show->id, sizeof(show->id), "%s", channel->channel_id);
	snprintf(show->title, sizeof(show->title), "%s", channel->title);
	snprintf(show->by, sizeof(show->by), "YouTube");
	snprintf(show->picture_url, sizeof(show->picture_url), "%s", channel->avatar_url);
	snprintf(show->latest, sizeof(show->latest), "%s", channel->thumb_video_id);
	show->episodes = channel->episode_count;
}

bool Shows_get(int index, Show* show) {
	const int feeds = Feeds_count();
	if (index >= 0 && index < feeds) {
		Feed feed;
		const bool there = Feeds_get(index, &feed);
		if (there)
			of_feed(&feed, show);
		return there;
	}
	const YTPChannel* channel = index >= feeds ? YTP_getSubscription(index - feeds) : NULL;
	if (channel)
		of_channel(channel, show);
	return channel != NULL;
}

int Shows_find(ShowKind kind, const char* id) {
	if (kind == SHOW_PODCAST)
		return Feeds_find(id);
	const int channel = YTP_findSubscription(id);
	return channel < 0 ? -1 : Feeds_count() + channel;
}

static void forget_begun(ShowKind kind, const char* show);

void Shows_leave(int index) {
	Show show;
	if (!Shows_get(index, &show))
		return;
	forget_begun(show.kind, show.id);
	if (show.kind == SHOW_PODCAST)
		Feeds_leave(show.id);
	else
		(void)YTP_unsubscribe(index - Feeds_count());
	changed = true;
}

// ------------------------------------------------------------------ new episodes

static struct {
	char channels[YTP_MAX_SUBS][YTP_ID_LEN]; /* still to be asked for */
	int count, answered, silent;
	Job *job, *feeds;
	bool runs;
} refresh;

typedef struct {
	char ids[FEEDS_MOST][sizeof(((Feed*)0)->id)];
	int count, answered;
} FeedsJob;

static void refresh_feeds(void* data, volatile bool* stop) {
	FeedsJob* job = data;
	for (int i = 0; i < job->count && !*stop; i++)
		job->answered += Feeds_refresh(job->ids[i], stop);
}

/* Of all of them, or of one; NULL: there is none */
static Job* ask_feeds(int index) {
	FeedsJob* job = calloc(1, sizeof(*job));
	Feed feed;
	for (int i = 0; job && i < FEEDS_MOST && Feeds_get(i, &feed); i++)
		if (index < 0 || index == i)
			snprintf(job->ids[job->count++], sizeof(job->ids[0]), "%s", feed.id);
	if (job && job->count)
		return Job_start(refresh_feeds, job, free);
	free(job);
	return NULL;
}

bool Shows_isRefreshing(void) {
	return refresh.runs;
}

bool Shows_refresh(int index) {
	const int feeds = Feeds_count();
	if (refresh.runs || !Shows_count())
		return false;
	refresh.count = refresh.answered = refresh.silent = 0;
	refresh.feeds = index < feeds ? ask_feeds(index) : NULL;
	for (int i = YTP_getSubscriptionCount() - 1; i >= 0; i--) /* the first one is asked for first */
		if (index < 0 || index - feeds == i)
			snprintf(refresh.channels[refresh.count++], sizeof(refresh.channels[0]), "%s", YTP_getSubscription(i)->channel_id);
	refresh.runs = refresh.feeds || refresh.count;
	changed = true;
	return refresh.runs;
}

static ShowsRefreshed ended;

ShowsRefreshed Shows_refreshed(void) {
	const ShowsRefreshed now = ended;
	ended = REFRESH_NOTHING;
	return now;
}

static void tend_refresh(void) {
	if (!refresh.runs)
		return;
	if (refresh.feeds && Job_done(refresh.feeds)) {
		FeedsJob* job = Job_take(&refresh.feeds);
		*(job && job->answered ? &refresh.answered : &refresh.silent) += 1;
		free(job);
		changed = true;
	}
	if (refresh.job) {
		const YTPRefreshed state = YTP_takeRefreshed(&refresh.job);
		if (state == YTP_REFRESH_RUNS)
			return;
		*(state == YTP_REFRESHED ? &refresh.answered : &refresh.silent) += 1;
		changed = true;
	}
	if (refresh.count)
		refresh.job = YTP_refresh(refresh.channels[--refresh.count]);
	else if (!refresh.feeds) {
		refresh.runs = false;
		ended = refresh.answered || !refresh.silent ? REFRESH_DONE : REFRESH_NO_ANSWER;
		changed = true;
	}
}

bool Shows_areOld(void) {
	const int64_t now = time(NULL);
	Feed feed;
	for (int i = 0; Feeds_get(i, &feed); i++)
		if (now - feed.asked_at > OLD_S)
			return true;
	/* a channel's file only changes with its films: a quiet one is asked for each time the app is opened */
	for (int i = 0; i < YTP_getSubscriptionCount(); i++)
		if (now - YTP_refreshedAt(YTP_getSubscription(i)->channel_id) > OLD_S)
			return true;
	return false;
}

// ------------------------------------------------------------------ looking for others

static struct {
	FoundShow* list;
	int count, room;
	bool podcasts_answered, channels_answered;
	Job *channels, *podcasts;
} look;

#define FOUND_MOST 50
#define TOP_MOST 25
#define TOP_FILE FEEDS_FOLDER "/top.json"
#define TOP_FRESH_S DAY

static const RecordField found_fields[] = {
	RECORD_FIELD("id", RECORD_TEXT, PodcastFound, id), RECORD_FIELD("title", RECORD_TEXT, PodcastFound, title), RECORD_FIELD("author", RECORD_TEXT, PodcastFound, author),
	RECORD_FIELD("genre", RECORD_TEXT, PodcastFound, genre), RECORD_FIELD("picture", RECORD_TEXT, PodcastFound, picture), RECORD_FIELD("feed", RECORD_TEXT, PodcastFound, feed)};
static const RecordType found_type = RECORD_TYPE(PodcastFound, found_fields);

typedef struct {
	char words[256]; /* "": what the country listens to most */
	char country[8];
	PodcastFound found[FOUND_MOST];
	int count; /* -1: no answer */
} PodcastsJob;

/* The list of a country is another one every day. */
static void look_for_podcasts(void* data, volatile bool* stop) {
	PodcastsJob* job = data;
	struct stat info;
	if (job->words[0]) {
		job->count = Podcast_search(job->words, job->found, FOUND_MOST, stop);
		return;
	}
	if (stat(TOP_FILE, &info) == 0 && time(NULL) - info.st_mtime < TOP_FRESH_S && (job->count = Record_read(TOP_FILE, &found_type, job->found, TOP_MOST)) > 0)
		return;
	job->count = Podcast_top(job->country, job->found, FOUND_MOST, stop);
	if (job->count > 0)
		job->count = Podcast_keepFree(job->found, job->count, TOP_MOST, stop);
	if (job->count > 0 && !*stop)
		(void)Record_write(TOP_FILE, &found_type, job->found, job->count);
}

static void add_found(const FoundShow* found) {
	if (look.count == look.room) {
		const int room = look.room ? look.room * 2 : 32;
		FoundShow* list = realloc(look.list, sizeof(*list) * (size_t)room);
		if (!list)
			return;
		look.list = list;
		look.room = room;
	}
	look.list[look.count++] = *found;
}

void Shows_stopLooking(void) {
	Job_leave(&look.channels);
	Job_leave(&look.podcasts);
	look.count = 0;
}

void Shows_look(const char* words) {
	char country[8] = "";
	Shows_stopLooking();
	look.podcasts_answered = look.channels_answered = false;
	(void)Country_code(country, sizeof(country));
	PodcastsJob* job = calloc(1, sizeof(*job));
	if (job) {
		snprintf(job->words, sizeof(job->words), "%s", words ? words : "");
		snprintf(job->country, sizeof(job->country), "%s", Podcast_hasTop(country) ? country : "us");
		for (char* c = job->country; *c; c++)
			*c = (char)tolower((unsigned char)*c);
		look.podcasts = Job_start(look_for_podcasts, job, free);
	}
	look.channels = YTP_find(words ? words : strcmp(country, "VN") == 0 ? "podcast việt nam"
																		: "podcast");
	changed = true;
}

static void add_podcast(const PodcastFound* podcast) {
	FoundShow found = {.kind = SHOW_PODCAST};
	snprintf(found.id, sizeof(found.id), "%s", podcast->id);
	snprintf(found.title, sizeof(found.title), "%s", podcast->title);
	snprintf(found.by, sizeof(found.by), "%s", podcast->author);
	snprintf(found.feed, sizeof(found.feed), "%s", podcast->feed);
	snprintf(found.picture_url, sizeof(found.picture_url), "%s", podcast->picture);
	add_found(&found);
}

static void tend_look(void) {
	if (look.podcasts && Job_done(look.podcasts)) {
		PodcastsJob* job = Job_take(&look.podcasts);
		look.podcasts_answered = job && job->count >= 0;
		for (int i = 0; job && i < job->count; i++)
			add_podcast(&job->found[i]);
		free(job);
		changed = true;
	}
	/* after the podcasts, so that nothing moves away under the one that is chosen */
	if (look.channels && !look.podcasts) {
		static YTPFound found;
		if (!YTP_takeFound(&look.channels, &found))
			return;
		look.channels_answered = found.answered;
		for (int i = 0; i < found.count; i++) {
			FoundShow show = {.kind = SHOW_CHANNEL};
			snprintf(show.id, sizeof(show.id), "%s", found.channels[i].channel_id);
			snprintf(show.title, sizeof(show.title), "%s", found.channels[i].title);
			snprintf(show.picture_url, sizeof(show.picture_url), "%s", found.channels[i].avatar_url);
			add_found(&show);
		}
		changed = true;
	}
}

int Shows_found(const FoundShow** found, bool* looking, bool* silent) {
	*found = look.list;
	*looking = look.podcasts || look.channels;
	*silent = !*looking && !look.podcasts_answered && !look.channels_answered;
	return look.count;
}

int Shows_indexOf(const FoundShow* found) {
	if (found->kind == SHOW_CHANNEL)
		return Shows_find(SHOW_CHANNEL, found->id);
	return Feeds_findBy(found->id, found->feed);
}

int Shows_follow(const FoundShow* found) {
	changed = true;
	if (found->kind == SHOW_CHANNEL) {
		const int channel = YTP_subscribe(found->id, found->title, found->picture_url);
		const int index = channel < 0 ? -1 : Feeds_count() + channel;
		if (index >= 0)
			(void)Shows_refresh(index);
		return index;
	}
	return Feeds_follow(found->id, found->feed, NULL);
}

const char* Shows_problem(void) {
	const char* problem = Feeds_problem();
	return problem[0] ? problem : N_("It could not be subscribed");
}

// ------------------------------------------------------------------ episodes, read by a thread

typedef struct {
	EpisodeList list;
	Feed* feeds;
	YTPChannel* channels;
	int feed_count, channel_count, room;
} EpisodesJob;

static int64_t day_as_time(const char* day) {
	struct tm noon = {.tm_hour = 12, .tm_isdst = -1};
	if (strlen(day) != 8 || sscanf(day, "%4d%2d%2d", &noon.tm_year, &noon.tm_mon, &noon.tm_mday) != 3)
		return 0;
	noon.tm_year -= 1900;
	noon.tm_mon--;
	return mktime(&noon);
}

/* A feed's text without its markup, on one line */
static void plain_text(const char* html, char* out, size_t size) {
	static const struct {
		const char *name, *text;
	} entities[] = {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}, {"&#39;", "'"}, {"&nbsp;", " "}};
	size_t n = 0;
	bool in_tag = false;
	for (const char* p = html; *p && n + 1 < size; p++) {
		char c = *p;
		if (c == '<' || c == '>') {
			in_tag = c == '<';
			c = ' '; /* a paragraph's end is a space between two sentences */
		} else if (in_tag)
			continue;
		for (size_t i = 0; c == '&' && i < sizeof(entities) / sizeof(entities[0]); i++)
			if (strncmp(p, entities[i].name, strlen(entities[i].name)) == 0) {
				p += strlen(entities[i].name) - 1;
				c = entities[i].text[0];
				break;
			}
		if (c == '\n' || c == '\r' || c == '\t')
			c = ' ';
		if (c != ' ' || (n > 0 && out[n - 1] != ' '))
			out[n++] = c;
	}
	n -= n > 0 && out[n - 1] == ' ';
	out[n] = '\0';
}

static void of_podcast(const Feed* feed, const FeedEpisode* from, Episode* to) {
	char path[800];
	memset(to, 0, sizeof(*to));
	to->kind = SHOW_PODCAST;
	snprintf(to->show, sizeof(to->show), "%s", feed->id);
	snprintf(to->id, sizeof(to->id), "%s", from->is.id);
	snprintf(to->title, sizeof(to->title), "%s", from->is.title);
	snprintf(to->show_title, sizeof(to->show_title), "%s", feed->title);
	snprintf(to->address, sizeof(to->address), "%s", from->is.url);
	plain_text(from->is.about, to->about, sizeof(to->about));
	to->seconds = from->is.seconds;
	to->progress = from->heard;
	to->when = from->is.when;
	to->fresh = from->fresh;
	Feeds_file(feed->title, from->is.title, path, sizeof(path));
	to->on_card = access(path, F_OK) == 0;
}

static void of_film(const YTPChannel* channel, const YTPEpisode* from, Episode* to) {
	memset(to, 0, sizeof(*to));
	to->kind = SHOW_CHANNEL;
	snprintf(to->show, sizeof(to->show), "%s", channel->channel_id);
	snprintf(to->id, sizeof(to->id), "%s", from->video_id);
	snprintf(to->title, sizeof(to->title), "%s", from->title);
	snprintf(to->show_title, sizeof(to->show_title), "%s", channel->title);
	(void)OnlineSong_path(to->address, sizeof(to->address), from->video_id, from->title, channel->title, false);
	to->seconds = from->duration_sec;
	to->progress = from->progress_sec;
	to->when = from->published ? from->published : day_as_time(from->upload_date);
	to->on_card = from->downloaded;
}

static bool is_wanted(const EpisodesJob* job, const Episode* episode, int64_t since) {
	return job->list.of == EPISODES_OF_SHOW || (job->list.of == EPISODES_KEPT && episode->on_card) ||
		   (job->list.of == EPISODES_NEW && episode->when > since && episode->progress >= 0);
}

static void add_episode(EpisodesJob* job, const Episode* episode) {
	if (job->list.count == job->room) {
		const int room = job->room ? job->room * 2 : 64;
		Episode* items = realloc(job->list.items, sizeof(*items) * (size_t)room);
		if (!items)
			return;
		job->list.items = items;
		job->room = room;
	}
	job->list.items[job->list.count++] = *episode;
}

static int by_day(const void* a, const void* b) {
	const Episode *x = a, *y = b;
	return x->when < y->when ? 1 : x->when > y->when ? -1
													 : 0;
}

/* A show without a single file is not read for them. */
static bool has_files(const char* folder) {
	DIR* directory = opendir(folder);
	bool some = false;
	for (struct dirent* entry; directory && !some && (entry = readdir(directory));)
		some = entry->d_name[0] != '.';
	if (directory)
		closedir(directory);
	return some;
}

static void read_episodes(void* data, volatile bool* stop) {
	EpisodesJob* job = data;
	const int64_t since = time(NULL) - (int64_t)NEW_DAYS * DAY;
	FeedEpisode* podcast = job->feed_count ? malloc(sizeof(*podcast) * FEED_EPISODES_MOST) : NULL;
	YTPEpisode* films = job->channel_count ? malloc(sizeof(*films) * YTP_MAX_EPISODES) : NULL;
	Episode episode;
	char path[800];
	for (int i = 0; podcast && i < job->feed_count && !__atomic_load_n(stop, __ATOMIC_ACQUIRE); i++) {
		const Feed* feed = &job->feeds[i];
		Feeds_file(feed->title, "x", path, sizeof(path));
		*strrchr(path, '/') = '\0';
		if (job->list.of == EPISODES_KEPT && !has_files(path))
			continue;
		const int count = Feeds_episodes(feed, podcast, FEED_EPISODES_MOST);
		for (int j = 0; j < count; j++) {
			of_podcast(feed, &podcast[j], &episode);
			if (is_wanted(job, &episode, since))
				add_episode(job, &episode);
		}
	}
	for (int i = 0; films && i < job->channel_count && !__atomic_load_n(stop, __ATOMIC_ACQUIRE); i++) {
		const int count = YTP_readEpisodes(job->channels[i].channel_id, films, YTP_MAX_EPISODES);
		for (int j = 0; j < count; j++) {
			of_film(&job->channels[i], &films[j], &episode);
			if (is_wanted(job, &episode, since))
				add_episode(job, &episode);
		}
	}
	free(podcast);
	free(films);
	if (job->list.of == EPISODES_NEW && job->list.count) {
		qsort(job->list.items, (size_t)job->list.count, sizeof(Episode), by_day);
		if (job->list.count > NEW_MOST)
			job->list.count = NEW_MOST;
	}
}

void Episodes_drop(void* data) {
	EpisodesJob* job = data;
	if (!job)
		return;
	free(job->list.items);
	free(job->feeds);
	free(job->channels);
	free(job);
}

Job* Episodes_ask(EpisodesOf of, int show) {
	const int feeds = Feeds_count(), channels = YTP_getSubscriptionCount();
	Show one = {0};
	EpisodesJob* job = calloc(1, sizeof(*job));
	if (!job || (of == EPISODES_OF_SHOW && !Shows_get(show, &one))) {
		free(job);
		return NULL;
	}
	job->list.of = of;
	snprintf(job->list.show, sizeof(job->list.show), "%s", one.id);
	job->feeds = calloc((size_t)feeds + 1, sizeof(*job->feeds));
	job->channels = calloc((size_t)channels + 1, sizeof(*job->channels));
	for (int i = 0; job->feeds && i < feeds; i++)
		if (of != EPISODES_OF_SHOW || i == show)
			job->feed_count += Feeds_get(i, &job->feeds[job->feed_count]);
	for (int i = 0; job->channels && i < channels; i++)
		if (of != EPISODES_OF_SHOW || feeds + i == show)
			job->channels[job->channel_count++] = *YTP_getSubscription(i);
	return Job_start(read_episodes, job, Episodes_drop);
}

// ------------------------------------------------------------------ one of them

/* Its address; valid until the next call */
static const char* feed_url_of(const char* id) {
	static Feed feed;
	return Feeds_get(Feeds_find(id), &feed) ? feed.url : "";
}

EpisodePlace Episode_place(const Episode* episode, int* percent) {
	*percent = 0;
	if (episode->kind == SHOW_PODCAST) {
		const FeedDownloadState state = FeedDownloads_state(feed_url_of(episode->show), episode->id, percent);
		if (state != FEED_DOWNLOAD_NONE)
			return state == FEED_DOWNLOAD_COMES ? EPISODE_COMES : state == FEED_DOWNLOAD_FAILED ? EPISODE_FAILED
																								: EPISODE_WAITS;
	} else {
		YTPWaiting coming;
		if (YTP_getComing(episode->id, &coming)) {
			*percent = coming.percent;
			return coming.failed ? EPISODE_FAILED : coming.loading ? EPISODE_COMES
																   : EPISODE_WAITS;
		}
	}
	return episode->on_card ? EPISODE_ON_CARD : EPISODE_AWAY;
}

bool Episode_file(const Episode* episode, char* path, size_t size) {
	if (episode->kind == SHOW_CHANNEL)
		return YTP_episodeDownloaded(episode->show, episode->id, path, (int)size);
	Feeds_file(episode->show_title, episode->title, path, size);
	int percent;
	const EpisodePlace place = Episode_place(episode, &percent);
	return place != EPISODE_COMES && access(path, F_OK) == 0;
}

bool Episode_captions(const Episode* episode, char* path, size_t size) {
	return episode->kind == SHOW_CHANNEL && YTP_subtitlePath(episode->show, episode->id, path, (int)size);
}

int Episode_progress(const Episode* episode) {
	return episode->kind == SHOW_CHANNEL ? YTP_getProgress(episode->id) : Feeds_progress(feed_url_of(episode->show), episode->id);
}

void Episode_setProgress(const Episode* episode, int seconds, bool flush) {
	if (episode->kind == SHOW_CHANNEL) {
		YTP_saveProgress(episode->id, seconds);
		return;
	}
	Feeds_setProgress(feed_url_of(episode->show), episode->id, seconds);
	if (flush)
		Feeds_writeProgress();
}

void Episode_heard(const Episode* episode) {
	if (episode->fresh && episode->kind == SHOW_PODCAST)
		Feeds_heard(episode->show);
	changed = true;
}

bool Episode_download(const Episode* episode) {
	changed = true;
	if (episode->kind == SHOW_CHANNEL)
		return YTP_queueDownload(episode->show, episode->id, episode->title);
	FeedDownload one = {.state = FEED_DOWNLOAD_WAITS};
	snprintf(one.feed, sizeof(one.feed), "%s", feed_url_of(episode->show));
	snprintf(one.show_title, sizeof(one.show_title), "%s", episode->show_title);
	snprintf(one.id, sizeof(one.id), "%s", episode->id);
	snprintf(one.title, sizeof(one.title), "%s", episode->title);
	snprintf(one.url, sizeof(one.url), "%s", episode->address);
	return one.feed[0] && FeedDownloads_add(&one);
}

void Episode_cancel(const Episode* episode) {
	changed = true;
	if (episode->kind == SHOW_CHANNEL)
		YTP_cancelDownload(episode->id);
	else
		FeedDownloads_cancel(feed_url_of(episode->show), episode->id);
}

void Episode_remove(const Episode* episode) {
	char path[800];
	changed = true;
	if (episode->kind == SHOW_CHANNEL)
		(void)YTP_deleteDownload(episode->show, episode->id);
	else if (Episode_file(episode, path, sizeof(path)))
		(void)unlink(path);
}

int Episodes_coming(Episode* items, int most) {
	static FeedDownload queue[FEED_DOWNLOADS_MOST];
	const int feeds = FeedDownloads_all(queue, FEED_DOWNLOADS_MOST);
	int count = 0;
	for (int i = 0; i < feeds && count < most; i++) {
		Feed feed;
		Episode* to = &items[count];
		if (!Feeds_get(Feeds_findBy("", queue[i].feed), &feed))
			continue;
		memset(to, 0, sizeof(*to));
		snprintf(to->show, sizeof(to->show), "%s", feed.id);
		snprintf(to->id, sizeof(to->id), "%s", queue[i].id);
		snprintf(to->title, sizeof(to->title), "%s", queue[i].title);
		snprintf(to->show_title, sizeof(to->show_title), "%s", queue[i].show_title);
		snprintf(to->address, sizeof(to->address), "%s", queue[i].url);
		count++;
	}
	YTPWaiting film;
	for (int i = 0; count < most && YTP_getWaiting(i, &film); i++) {
		const int channel = YTP_findSubscription(film.channel_id);
		Episode* to = &items[count++];
		memset(to, 0, sizeof(*to));
		to->kind = SHOW_CHANNEL;
		snprintf(to->show, sizeof(to->show), "%s", film.channel_id);
		snprintf(to->id, sizeof(to->id), "%s", film.video_id);
		snprintf(to->title, sizeof(to->title), "%s", film.title);
		snprintf(to->show_title, sizeof(to->show_title), "%s", channel >= 0 ? YTP_getSubscription(channel)->title : "YouTube");
		(void)OnlineSong_path(to->address, sizeof(to->address), film.video_id, film.title, to->show_title, false);
	}
	return count;
}

bool Episode_complete(Episode* episode) {
	const int index = Shows_find(episode->kind, episode->show);
	EpisodesJob job = {.list = {.of = EPISODES_OF_SHOW}};
	Feed feed;
	YTPChannel channel;
	volatile bool stop = false;
	bool found = false;
	if (index < 0)
		return false;
	if (episode->kind == SHOW_PODCAST) {
		job.feed_count = Feeds_get(index, &feed);
		job.feeds = &feed;
	} else {
		channel = *YTP_getSubscription(index - Feeds_count());
		job.channels = &channel;
		job.channel_count = 1;
	}
	read_episodes(&job, &stop);
	for (int i = 0; i < job.list.count && !found; i++)
		if (strcmp(job.list.items[i].id, episode->id) == 0) {
			*episode = job.list.items[i];
			found = true;
		}
	free(job.list.items);
	return found;
}

// ------------------------------------------------------------------ what was begun

#define BEGUN_FILE APP_DATA "/begun.txt"

/* A line each: kind, show, id, length, address, title, the show's title; tabs between them. */
static Episode begun[BEGUN_MOST];
static int begun_count;
static bool begun_read;

static void write_word(FILE* file, const char* text, char after) {
	for (; *text; text++)
		fputc((unsigned char)*text < 0x20 ? (*text == '\t' ? '\x1f' : ' ') : *text, file); /* an address has a tab in it */
	fputc(after, file);
}

static void save_begun(void) {
	FILE* file = fopen(BEGUN_FILE ".tmp", "w");
	if (!file)
		return;
	for (int i = 0; i < begun_count; i++) {
		const Episode* e = &begun[i];
		fprintf(file, "%d\t", e->kind);
		write_word(file, e->show, '\t');
		write_word(file, e->id, '\t');
		fprintf(file, "%d\t", e->seconds);
		write_word(file, e->address, '\t');
		write_word(file, e->title, '\t');
		write_word(file, e->show_title, '\n');
	}
	const bool failed = ferror(file) != 0;
	if (fclose(file) != 0 || failed || rename(BEGUN_FILE ".tmp", BEGUN_FILE) != 0)
		unlink(BEGUN_FILE ".tmp");
}

static void take_word(char** at, char* out, size_t size) {
	char* end = *at ? strchr(*at, '\t') : NULL;
	if (end)
		*end = '\0';
	snprintf(out, size, "%s", *at ? *at : "");
	for (char* c = out; *c; c++)
		if (*c == '\x1f')
			*c = '\t';
	*at = end ? end + 1 : NULL;
}

static void read_begun(void) {
	char line[1600], number[16];
	if (begun_read)
		return;
	begun_read = true;
	FILE* file = fopen(BEGUN_FILE, "r");
	while (file && begun_count < BEGUN_MOST && fgets(line, sizeof(line), file)) {
		Episode* e = &begun[begun_count];
		char* at = line;
		line[strcspn(line, "\r\n")] = '\0';
		memset(e, 0, sizeof(*e));
		take_word(&at, number, sizeof(number));
		e->kind = atoi(number) == SHOW_CHANNEL ? SHOW_CHANNEL : SHOW_PODCAST;
		take_word(&at, e->show, sizeof(e->show));
		take_word(&at, e->id, sizeof(e->id));
		take_word(&at, number, sizeof(number));
		e->seconds = atoi(number);
		take_word(&at, e->address, sizeof(e->address));
		at += at ? strspn(at, " ") : 0; /* some that were brought over begin so */
		take_word(&at, e->title, sizeof(e->title));
		take_word(&at, e->show_title, sizeof(e->show_title));
		if (e->show[0] && e->id[0] && Shows_find(e->kind, e->show) >= 0)
			begun_count++;
	}
	if (file)
		fclose(file);
}

int Begun_count(void) {
	return begun_count;
}

bool Begun_get(int index, Episode* episode) {
	if (index < 0 || index >= begun_count)
		return false;
	*episode = begun[index];
	return true;
}

static int begun_at(const Episode* episode) {
	for (int i = 0; i < begun_count; i++)
		if (begun[i].kind == episode->kind && strcmp(begun[i].show, episode->show) == 0 && strcmp(begun[i].id, episode->id) == 0)
			return i;
	return -1;
}

static void take_out(int at) {
	memmove(&begun[at], &begun[at + 1], sizeof(begun[0]) * (size_t)(begun_count - at - 1));
	begun_count--;
}

void Begun_add(const Episode* episode) {
	const Episode now = *episode;
	const int known = begun_at(&now);
	if (known == 0)
		return;
	if (known > 0)
		take_out(known);
	else if (begun_count == BEGUN_MOST)
		begun_count--;
	memmove(&begun[1], &begun[0], sizeof(begun[0]) * (size_t)begun_count);
	begun[0] = now;
	begun_count++;
	save_begun();
	changed = true;
}

void Begun_drop(const Episode* episode) {
	const int known = begun_at(episode);
	if (known < 0)
		return;
	take_out(known);
	save_begun();
	changed = true;
}

static void forget_begun(ShowKind kind, const char* show) {
	const int before = begun_count;
	for (int i = begun_count - 1; i >= 0; i--)
		if (begun[i].kind == kind && strcmp(begun[i].show, show) == 0)
			take_out(i);
	if (begun_count != before)
		save_begun();
}

// ------------------------------------------------------------------ the app's

void Shows_init(void) {
	Feeds_open();
	FeedDownloads_open();
	(void)YTP_init();
	read_begun();
}

void Shows_quit(void) {
	Job_leave(&refresh.job);
	Job_leave(&refresh.feeds);
	Shows_stopLooking();
	FeedDownloads_close();
	Feeds_close();
	YTP_cleanup();
}

void Shows_tick(void) {
	static unsigned stamp;
	YTP_update();
	tend_refresh();
	tend_look();
	const unsigned now = FeedDownloads_stamp();
	changed |= YTP_pollChanged() || now != stamp;
	stamp = now;
}

/* What nobody looks at can wait: podcasts are not asked any more, and episodes go on coming afterwards. */
void Shows_setDark(bool dark) {
	if (dark) {
		Shows_stopLooking();
		Job_leave(&refresh.feeds);
	}
	FeedDownloads_setDark(dark);
}

bool Shows_poll(void) {
	const bool now = changed;
	changed = false;
	return now;
}
