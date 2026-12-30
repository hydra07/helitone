#include "youtube_podcast.h"
#include "platform/platform.h"
#include "yt_dlp.h"
#include "parson/parson.h"
#include "page.h"
#include "news.h"
#include "save_song.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ctype.h>
#include <sys/stat.h>
#include <dirent.h>
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include "nxnet/job.h"
#include "nxapi/youtube.h"
#include "nxui/app/ui_language.h"

/*
 * Channels of YouTube as shows. What they are and what they have is asked of YouTube directly
 * (nxapi/youtube.h), and the files are fetched here too (save_song.h); yt-dlp gets what cannot be had so. All of it is for the UI's thread, but for what
 * says otherwise.
 */

static bool initialized = false;
static char data_dir[512];
static char subs_file[640];
static char progress_file[640];
static char continue_file[640];
static char download_root[640];

static YTPChannel subs[YTP_MAX_SUBS];
static int sub_count = 0;
static pthread_mutex_t progress_mutex = PTHREAD_MUTEX_INITIALIZER;

static YTPContinueEntry continue_list[YTP_MAX_CONTINUE];
static int continue_count = 0;

typedef struct {
	char channel_id[YTP_ID_LEN];
	char video_id[YTP_ID_LEN];
	char title[YTP_MAX_TITLE];
	bool failed;
} YTPDownloadRequest;
/* What is to be fetched, the one that is on its way first; only for as long as the app is open. */
static YTPDownloadRequest waiting[YTP_MAX_WAITING];
static int waiting_count;

static YTPStatus download_status;
static volatile int fetched_percent; /* of the one that is fetched here */
static pthread_mutex_t dl_mutex = PTHREAD_MUTEX_INITIALIZER;
static YTPDownloadRequest download_request;
static volatile bool download_cancel = false;
static volatile bool download_pause_requested = false;
static volatile bool download_resume_requested = false;
static volatile bool download_worker_active = false;
static YTDLPProcess download_process;
static pthread_mutex_t download_proc_mutex = PTHREAD_MUTEX_INITIALIZER;
static pid_t download_pgid = -1;
static bool model_changed;

// ============================================================================
// Files
// ============================================================================

static bool name_has_prefix(const char* name, const char* prefix) {
	return strncmp(name, prefix, strlen(prefix)) == 0;
}

/* unlink every entry in dir whose name starts with prefix (no shell fork). */
static void unlink_prefixed(const char* dir, const char* prefix) {
	DIR* d = opendir(dir);
	if (!d)
		return;
	struct dirent* e;
	char path[YTP_MAX_URL];
	while ((e = readdir(d)) != NULL) {
		if (!name_has_prefix(e->d_name, prefix))
			continue;
		snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
		unlink(path);
	}
	closedir(d);
}

static void remove_partial_downloads(const char* dir, const char* video_id) {
	char prefix[YTP_ID_LEN + 8];
	snprintf(prefix, sizeof(prefix), ".dl_%s.", video_id);
	unlink_prefixed(dir, prefix);
}

/* Keep the best caption as "<video_id>.srt" (vi > en > any), drop the rest. */
static void finalize_captions(const char* dir, const char* video_id) {
	char prefix[YTP_ID_LEN + 8];
	snprintf(prefix, sizeof(prefix), "sub_%s.", video_id);
	size_t plen = strlen(prefix);
	char best[256] = "";
	int best_rank = 0;
	DIR* d = opendir(dir);
	if (!d)
		return;
	struct dirent* e;
	while ((e = readdir(d)) != NULL) {
		const char* n = e->d_name;
		size_t len = strlen(n);
		if (!name_has_prefix(n, prefix) || len < 4 || strcmp(n + len - 4, ".srt") != 0)
			continue;
		int rank = strncmp(n + plen, "vi", 2) == 0 ? 3 : strncmp(n + plen, "en", 2) == 0 ? 2
																						 : 1;
		if (rank > best_rank && len < sizeof(best)) {
			best_rank = rank;
			snprintf(best, sizeof(best), "%s", n);
		}
	}
	closedir(d);
	if (best[0]) {
		char from[YTP_MAX_URL], to[YTP_MAX_URL];
		snprintf(from, sizeof(from), "%s/%s", dir, best);
		snprintf(to, sizeof(to), "%s/%s.srt", dir, video_id);
		rename(from, to);
	}
	unlink_prefixed(dir, prefix);
}

static void mkdir_recursive(const char* path) {
	char tmp[512];
	snprintf(tmp, sizeof(tmp), "%s", path);
	size_t len = strlen(tmp);
	if (len && tmp[len - 1] == '/')
		tmp[len - 1] = '\0';
	for (char* p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			mkdir(tmp, 0755);
			*p = '/';
		}
	}
	mkdir(tmp, 0755);
}

static void channel_dir(const char* channel_id, char* buf, int n) {
	snprintf(buf, n, "%s/dl/%s", data_dir, channel_id);
}

static void episodes_cache_path(const char* channel_id, char* buf, int n) {
	snprintf(buf, n, "%s/ep_%s.json", data_dir, channel_id);
}

/* What yt-dlp makes; .opus are those of earlier versions. */
static void episode_path(const char* channel_id, const char* video_id, const char* ending, char* buf, int n) {
	char dir[640];
	channel_dir(channel_id, dir, sizeof(dir));
	snprintf(buf, n, "%s/%s%s", dir, video_id, ending);
}

bool YTP_episodeDownloaded(const char* channel_id, const char* video_id, char* path_out, int path_size) {
	static const char* const endings[] = {".m4a", ".opus"};
	char path[YTP_MAX_URL + 256];
	for (int i = 0; i < 2; i++) {
		episode_path(channel_id, video_id, endings[i], path, sizeof(path));
		if (access(path, F_OK) == 0) {
			if (path_out)
				snprintf(path_out, path_size, "%s", path);
			return true;
		}
	}
	return false;
}

bool YTP_subtitlePath(const char* channel_id, const char* video_id, char* buf, int buf_size) {
	episode_path(channel_id, video_id, ".srt", buf, buf_size);
	return access(buf, F_OK) == 0;
}

void YTP_episodeThumbUrl(const char* video_id, char* buf, int buf_size) {
	Yt_pictureNamed(video_id, "hqdefault", buf, (size_t)buf_size);
}

void YTP_thumbCachePath(const char* video_id, char* buf, int buf_size) {
	snprintf(buf, buf_size, "%s/thumbs/%s.jpg", data_dir, video_id ? video_id : "");
}

void YTP_channelAvatarPath(const char* channel_id, char* buf, int buf_size) {
	snprintf(buf, buf_size, "%s/thumbs/ch_%s.jpg", data_dir, channel_id ? channel_id : "");
}

// ============================================================================
// Persistence
// ============================================================================

static void load_subscriptions(void) {
	sub_count = 0;
	JSON_Value* root = json_parse_file(subs_file);
	if (!root)
		return;
	JSON_Array* arr = json_value_get_array(root);
	if (arr) {
		size_t n = json_array_get_count(arr);
		for (size_t i = 0; i < n && sub_count < YTP_MAX_SUBS; i++) {
			JSON_Object* o = json_array_get_object(arr, i);
			if (!o)
				continue;
			const char* id = json_object_get_string(o, "channel_id");
			const char* title = json_object_get_string(o, "title");
			if (!id)
				continue;
			char clean_id[YTP_ID_LEN];
			char clean_title[YTP_MAX_TITLE];
			strncpy(clean_id, id, sizeof(clean_id) - 1);
			clean_id[sizeof(clean_id) - 1] = '\0';
			strncpy(clean_title, title ? title : id, sizeof(clean_title) - 1);
			clean_title[sizeof(clean_title) - 1] = '\0';
			char* tab_id = strchr(clean_id, '\t');
			if (!tab_id)
				tab_id = strstr(clean_id, "\\t");
			if (tab_id) {
				if (tab_id == strstr(clean_id, "\\t")) {
					*tab_id = '\0';
					if (!title || strcmp(title, id) == 0) {
						strncpy(clean_title, tab_id + 2, sizeof(clean_title) - 1);
					}
				} else {
					*tab_id = '\0';
					if (!title || strcmp(title, id) == 0) {
						strncpy(clean_title, tab_id + 1, sizeof(clean_title) - 1);
					}
				}
			}
			YTPChannel* c = &subs[sub_count++];
			memset(c, 0, sizeof(*c));
			strncpy(c->channel_id, clean_id, YTP_ID_LEN - 1);
			strncpy(c->title, clean_title, YTP_MAX_TITLE - 1);
			c->episode_count = (int)json_object_get_number(o, "episode_count");
			const char* tvid = json_object_get_string(o, "thumb_video_id");
			if (tvid)
				strncpy(c->thumb_video_id, tvid, YTP_ID_LEN - 1);
			const char* aurl = json_object_get_string(o, "avatar_url");
			if (aurl)
				strncpy(c->avatar_url, aurl, sizeof(c->avatar_url) - 1);
		}
	}
	json_value_free(root);
}

static void save_subscriptions(void) {
	JSON_Value* root = json_value_init_array();
	JSON_Array* arr = json_value_get_array(root);
	for (int i = 0; i < sub_count; i++) {
		JSON_Value* v = json_value_init_object();
		JSON_Object* o = json_value_get_object(v);
		json_object_set_string(o, "channel_id", subs[i].channel_id);
		json_object_set_string(o, "title", subs[i].title);
		json_object_set_number(o, "episode_count", subs[i].episode_count);
		json_object_set_string(o, "thumb_video_id", subs[i].thumb_video_id);
		if (subs[i].avatar_url[0])
			json_object_set_string(o, "avatar_url", subs[i].avatar_url);
		json_array_append_value(arr, v);
	}
	char temporary[sizeof(subs_file) + 16];
	snprintf(temporary, sizeof(temporary), "%s.part", subs_file);
	if (json_serialize_to_file(root, temporary) == JSONSuccess) {
		if (rename(temporary, subs_file) != 0)
			unlink(temporary);
	} else {
		unlink(temporary);
	}
	json_value_free(root);
}

static void save_episodes_cache(const char* channel_id, const YTPEpisode* items, int count) {
	char path[640];
	episodes_cache_path(channel_id, path, sizeof(path));
	JSON_Value* root = json_value_init_array();
	JSON_Array* arr = json_value_get_array(root);
	for (int i = 0; i < count; i++) {
		JSON_Value* v = json_value_init_object();
		JSON_Object* o = json_value_get_object(v);
		json_object_set_string(o, "video_id", items[i].video_id);
		json_object_set_string(o, "title", items[i].title);
		json_object_set_number(o, "duration_sec", items[i].duration_sec);
		json_object_set_string(o, "upload_date", items[i].upload_date);
		if (items[i].published)
			json_object_set_number(o, "published", (double)items[i].published);
		json_array_append_value(arr, v);
	}
	char temporary[672];
	snprintf(temporary, sizeof(temporary), "%s.part", path);
	if (json_serialize_to_file(root, temporary) == JSONSuccess)
		rename(temporary, path);
	unlink(temporary);
	json_value_free(root);
}

static JSON_Value* read_progress(void) {
	pthread_mutex_lock(&progress_mutex);
	JSON_Value* root = json_parse_file(progress_file);
	pthread_mutex_unlock(&progress_mutex);
	return root;
}

int YTP_readEpisodes(const char* channel_id, YTPEpisode* out, int most) {
	char path[640];
	int count = 0;
	episodes_cache_path(channel_id, path, sizeof(path));
	JSON_Value* root = json_parse_file(path);
	const JSON_Array* all = json_value_get_array(root);
	JSON_Value* progress = all ? read_progress() : NULL;
	const JSON_Object* positions = json_value_get_object(progress);
	for (size_t i = 0; i < json_array_get_count(all) && count < most; i++) {
		const JSON_Object* o = json_array_get_object(all, i);
		const char *id = json_object_get_string(o, "video_id"), *title = json_object_get_string(o, "title"), *day = json_object_get_string(o, "upload_date");
		if (!id || !id[0])
			continue;
		YTPEpisode* e = &out[count++];
		memset(e, 0, sizeof(*e));
		snprintf(e->video_id, sizeof(e->video_id), "%s", id);
		snprintf(e->title, sizeof(e->title), "%s", title ? title : id);
		snprintf(e->upload_date, sizeof(e->upload_date), "%s", day ? day : "");
		e->duration_sec = (int)json_object_get_number(o, "duration_sec");
		e->published = (int64_t)json_object_get_number(o, "published");
		e->downloaded = YTP_episodeDownloaded(channel_id, id, NULL, 0);
		e->progress_sec = positions ? (int)json_object_get_number(positions, id) : 0;
	}
	json_value_free(progress);
	json_value_free(root);
	return count;
}

void YTP_saveProgress(const char* video_id, int position_sec) {
	if (!video_id || !video_id[0])
		return;
	pthread_mutex_lock(&progress_mutex);
	JSON_Value* root = json_parse_file(progress_file);
	if (!json_value_get_object(root)) {
		json_value_free(root);
		root = json_value_init_object();
	}
	json_object_set_number(json_value_get_object(root), video_id, position_sec);
	char temporary[672];
	snprintf(temporary, sizeof(temporary), "%s.part", progress_file);
	if (json_serialize_to_file(root, temporary) == JSONSuccess)
		rename(temporary, progress_file);
	unlink(temporary);
	json_value_free(root);
	pthread_mutex_unlock(&progress_mutex);
}

int YTP_getProgress(const char* video_id) {
	JSON_Value* root = video_id && video_id[0] ? read_progress() : NULL;
	const JSON_Object* o = json_value_get_object(root);
	const int seconds = o && json_object_has_value(o, video_id) ? (int)json_object_get_number(o, video_id) : 0;
	json_value_free(root);
	return seconds;
}

/* Of the versions that kept a list for channels alone (features/podcast/shows.c has it now) */
static void load_continue(void) {
	JSON_Value* root = json_parse_file(continue_file);
	const JSON_Array* all = json_value_get_array(root);
	continue_count = 0;
	for (size_t i = 0; i < json_array_get_count(all) && continue_count < YTP_MAX_CONTINUE; i++) {
		const JSON_Object* o = json_array_get_object(all, i);
		const char *video = json_object_get_string(o, "video_id"), *channel = json_object_get_string(o, "channel_id");
		const char *title = json_object_get_string(o, "episode_title"), *channel_title = json_object_get_string(o, "channel_title");
		if (!video || !channel)
			continue;
		YTPContinueEntry* e = &continue_list[continue_count++];
		snprintf(e->video_id, sizeof(e->video_id), "%s", video);
		snprintf(e->channel_id, sizeof(e->channel_id), "%s", channel);
		snprintf(e->episode_title, sizeof(e->episode_title), "%s", title ? title : "");
		snprintf(e->channel_title, sizeof(e->channel_title), "%s", channel_title ? channel_title : "");
	}
	json_value_free(root);
}

const YTPContinueEntry* YTP_getContinue(int index) {
	return index >= 0 && index < continue_count ? &continue_list[index] : NULL;
}

// ============================================================================
// Subscriptions
// ============================================================================

int YTP_getSubscriptionCount(void) {
	return sub_count;
}

int YTP_findSubscription(const char* channel_id) {
	if (!channel_id || !channel_id[0])
		return -1;
	for (int i = 0; i < sub_count; i++)
		if (strcmp(subs[i].channel_id, channel_id) == 0)
			return i;
	return -1;
}

YTPChannel* YTP_getSubscription(int index) {
	if (index < 0 || index >= sub_count)
		return NULL;
	return &subs[index];
}

bool YTP_isSubscribed(const char* channel_id) {
	return YTP_findSubscription(channel_id) >= 0;
}

int YTP_subscribe(const char* channel_id, const char* title, const char* avatar_url) {
	if (!channel_id || !channel_id[0] || (sub_count >= YTP_MAX_SUBS && !YTP_isSubscribed(channel_id)))
		return -1;
	const int known = YTP_findSubscription(channel_id);
	if (known >= 0)
		return known;
	YTPChannel* c = &subs[sub_count++];
	memset(c, 0, sizeof(*c));
	snprintf(c->channel_id, sizeof(c->channel_id), "%s", channel_id);
	snprintf(c->title, sizeof(c->title), "%s", title && title[0] ? title : channel_id);
	snprintf(c->avatar_url, sizeof(c->avatar_url), "%s", avatar_url ? avatar_url : "");
	save_subscriptions();
	model_changed = true;
	return sub_count - 1;
}

/* The files in a channel's folder of ours, and the folder */
static void remove_folder(const char* dir) {
	DIR* d = opendir(dir);
	if (!d)
		return;
	struct dirent* e;
	char path[YTP_MAX_URL + 256];
	while ((e = readdir(d)) != NULL) {
		if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
			continue;
		snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
		unlink(path);
	}
	closedir(d);
	rmdir(dir);
}

int YTP_unsubscribe(int index) {
	char id[YTP_ID_LEN], path[640];
	if (index < 0 || index >= sub_count)
		return -1;
	snprintf(id, sizeof(id), "%s", subs[index].channel_id);
	for (int i = waiting_count - 1; i >= 0; i--)
		if (strcmp(waiting[i].channel_id, id) == 0) {
			char video[YTP_ID_LEN];
			snprintf(video, sizeof(video), "%s", waiting[i].video_id);
			YTP_cancelDownload(video);
		}
	memmove(&subs[index], &subs[index + 1], sizeof(subs[0]) * (size_t)(sub_count - index - 1));
	sub_count--;
	if (id[0]) {
		episodes_cache_path(id, path, sizeof(path));
		unlink(path);
		channel_dir(id, path, sizeof(path));
		remove_folder(path);
	}
	model_changed = true;
	save_subscriptions();
	return 0;
}

// ============================================================================
// Asking YouTube: jobs beside the page (nxnet/job.h)
// ============================================================================

typedef struct {
	char words[256];
	YTPFound found;
} FindJob;

static void take_channels(const YtPage* page, YTPFound* found) {
	for (int i = 0; i < page->count && found->count < YTP_MAX_RESULTS; i++) {
		const YtItem* item = &page->items[i];
		const char* id = item->kind == YT_CHANNEL ? item->id : item->channel_id;
		bool known = strncmp(id, "UC", 2) != 0;
		for (int j = 0; j < found->count && !known; j++)
			known = strcmp(found->channels[j].channel_id, id) == 0;
		if (known)
			continue;
		YTPSearchResult* to = &found->channels[found->count++];
		snprintf(to->channel_id, sizeof(to->channel_id), "%s", id);
		snprintf(to->title, sizeof(to->title), "%s", item->kind == YT_CHANNEL ? item->title : item->channel);
		snprintf(to->avatar_url, sizeof(to->avatar_url), "%s", item->kind == YT_CHANNEL ? item->picture : "");
	}
}

static void find(void* data, volatile bool* stop) {
	FindJob* job = data;
	YtPage page = {0};
	job->found.answered = Yt_search(job->words, YT_ONLY_CHANNELS, &page, stop);
	take_channels(&page, &job->found);
	Yt_freePage(&page);
}

Job* YTP_find(const char* words) {
	FindJob* job = calloc(1, sizeof(*job));
	if (!job)
		return NULL;
	snprintf(job->words, sizeof(job->words), "%s", words);
	return Job_start(find, job, free);
}

bool YTP_takeFound(Job** job, YTPFound* found) {
	if (!Job_done(*job))
		return false;
	FindJob* done = Job_take(job);
	*found = done->found;
	free(done);
	return true;
}

typedef struct {
	char channel_id[YTP_ID_LEN], first[YTP_ID_LEN];
	bool answered;
	int count;
} RefreshJob;

static void day_of(int64_t when, char* out, size_t size) {
	const time_t at = (time_t)when;
	struct tm day;
	out[0] = '\0';
	if (when > 0 && localtime_r(&at, &day))
		strftime(out, size, "%Y%m%d", &day);
}

/* Its page has the last hundred films, its feed the last fifteen with their times. */
static void refresh(void* data, volatile bool* stop) {
	RefreshJob* job = data;
	YtPage page = {0}, feed = {0};
	YTPEpisode* now = calloc(YTP_MAX_EPISODES * 2, sizeof(*now));
	if (!now)
		return;
	YTPEpisode* before = now + YTP_MAX_EPISODES;
	job->answered = Yt_channel(job->channel_id, false, &page, stop);
	while (job->answered && page.count < YTP_MAX_EPISODES && page.more && Yt_more(&page, stop)) {}
	if (job->answered)
		(void)Yt_feed(job->channel_id, &feed, stop);
	const int known = job->answered ? YTP_readEpisodes(job->channel_id, before, YTP_MAX_EPISODES) : 0;
	for (int i = 0; i < page.count && job->count < YTP_MAX_EPISODES; i++) {
		const YtItem* item = &page.items[i];
		if (item->kind != YT_VIDEO || item->upcoming || item->live)
			continue;
		YTPEpisode* e = &now[job->count++];
		snprintf(e->video_id, sizeof(e->video_id), "%s", item->id);
		snprintf(e->title, sizeof(e->title), "%s", item->title);
		e->duration_sec = item->seconds;
		for (int j = 0; j < feed.count && !e->published; j++)
			if (strcmp(feed.items[j].id, item->id) == 0)
				e->published = feed.items[j].published;
		for (int j = 0; j < known; j++)
			if (strcmp(before[j].video_id, item->id) == 0) {
				e->published = e->published ? e->published : before[j].published;
				snprintf(e->upload_date, sizeof(e->upload_date), "%s", before[j].upload_date);
			}
		if (e->published)
			day_of(e->published, e->upload_date, sizeof(e->upload_date));
	}
	/* the card is only written to when there is something new */
	bool same = job->count == known;
	for (int i = 0; i < job->count && same; i++)
		same = strcmp(now[i].video_id, before[i].video_id) == 0 && strcmp(now[i].title, before[i].title) == 0 && now[i].published == before[i].published;
	if (job->count && !same && !__atomic_load_n(stop, __ATOMIC_ACQUIRE))
		save_episodes_cache(job->channel_id, now, job->count);
	snprintf(job->first, sizeof(job->first), "%s", now[0].video_id);
	Yt_freePage(&page);
	Yt_freePage(&feed);
	free(now);
}

Job* YTP_refresh(const char* channel_id) {
	RefreshJob* job = calloc(1, sizeof(*job));
	if (!job)
		return NULL;
	snprintf(job->channel_id, sizeof(job->channel_id), "%s", channel_id);
	return Job_start(refresh, job, free);
}

YTPRefreshed YTP_takeRefreshed(Job** job) {
	if (!Job_done(*job))
		return YTP_REFRESH_RUNS;
	RefreshJob* done = Job_take(job);
	const int index = YTP_findSubscription(done->channel_id);
	const bool answered = done->answered;
	if (index >= 0 && answered && done->count) {
		YTPChannel* c = &subs[index];
		if (c->episode_count != done->count || strcmp(c->thumb_video_id, done->first) != 0) {
			c->episode_count = done->count;
			snprintf(c->thumb_video_id, sizeof(c->thumb_video_id), "%s", done->first);
			save_subscriptions();
		}
		model_changed = true;
	}
	free(done);
	return answered ? YTP_REFRESHED : YTP_REFRESH_FAILED;
}

int64_t YTP_refreshedAt(const char* channel_id) {
	char path[640];
	struct stat info;
	episodes_cache_path(channel_id, path, sizeof(path));
	return stat(path, &info) == 0 ? (int64_t)info.st_mtime : 0;
}

// ============================================================================
// Downloads (yt-dlp, one after the other)
// ============================================================================

static const YTPStatus* download_now(void) {
	static __thread YTPStatus snapshot;
	pthread_mutex_lock(&dl_mutex);
	snapshot = download_status;
	pthread_mutex_unlock(&dl_mutex);
	const int fetched = __atomic_load_n(&fetched_percent, __ATOMIC_RELAXED);
	if (snapshot.state == YTP_TASK_RUNNING && fetched > snapshot.progress_percent)
		snapshot.progress_percent = fetched;
	return &snapshot;
}

bool YTP_isDownloading(void) {
	return download_now()->state == YTP_TASK_RUNNING;
}

static void download_set_state(YTPTaskState state, const char* message) {
	pthread_mutex_lock(&dl_mutex);
	download_status.state = state;
	if (message)
		snprintf(download_status.message, sizeof(download_status.message), "%s", message);
	if (state == YTP_TASK_DONE)
		download_status.progress_percent = 100;
	pthread_mutex_unlock(&dl_mutex);
}

/* The page shows the message only while it is open, the line comes on any. */
static void download_failed(const YTPDownloadRequest* request, const char* folder, const char* message) {
	download_set_state(YTP_TASK_ERROR, message);
	News_notDownloaded(request->title, folder);
}

static void* download_thread(void* arg);
static int start_download_request(const YTPDownloadRequest* request) {
	YTPDownloadRequest* job = malloc(sizeof(*job));
	if (!job)
		return -1;
	*job = *request;
	pthread_mutex_lock(&dl_mutex);
	if (download_status.state == YTP_TASK_RUNNING ||
		__atomic_load_n(&download_worker_active, __ATOMIC_ACQUIRE) ||
		Dark_is() ||
		__atomic_load_n(&download_pause_requested, __ATOMIC_ACQUIRE)) {
		pthread_mutex_unlock(&dl_mutex);
		free(job);
		return -1;
	}
	download_request = *job;
	__atomic_store_n(&download_cancel, false, __ATOMIC_RELEASE);
	__atomic_store_n(&download_worker_active, true, __ATOMIC_RELEASE);
	memset(&download_status, 0, sizeof(download_status));
	download_status.state = YTP_TASK_RUNNING;
	snprintf(download_status.current_title, sizeof(download_status.current_title), "%s", job->title);
	pthread_t thread;
	int result = pthread_create(&thread, NULL, download_thread, job);
	if (result != 0) {
		__atomic_store_n(&download_worker_active, false, __ATOMIC_RELEASE);
		download_status.state = YTP_TASK_ERROR;
	}
	pthread_mutex_unlock(&dl_mutex);
	if (result != 0) {
		free(job);
		return -1;
	}
	pthread_detach(thread);
	return 0;
}

static void resume_download_request(void) {
	pthread_mutex_lock(&dl_mutex);
	YTPDownloadRequest request = download_request;
	pthread_mutex_unlock(&dl_mutex);
	(void)start_download_request(&request);
}

static void signal_download_process(void) {
	pthread_mutex_lock(&download_proc_mutex);
	pid_t pgid = download_pgid;
	if (pgid > 0)
		kill(-pgid, SIGTERM);
	pthread_mutex_unlock(&download_proc_mutex);
}

static int waiting_of(const char* video_id) {
	for (int i = 0; i < waiting_count; i++)
		if (strcmp(waiting[i].video_id, video_id) == 0)
			return i;
	return -1;
}

static bool is_on_its_way(const char* video_id) {
	pthread_mutex_lock(&dl_mutex);
	const bool is = strcmp(download_request.video_id, video_id) == 0 &&
					(download_status.state == YTP_TASK_RUNNING || download_status.state == YTP_TASK_PAUSED);
	pthread_mutex_unlock(&dl_mutex);
	return is;
}

bool YTP_queueDownload(const char* channel_id, const char* video_id, const char* title) {
	const int known = waiting_of(video_id);
	if (known >= 0) {
		waiting[known].failed = false;
	} else if (waiting_count < YTP_MAX_WAITING) {
		YTPDownloadRequest* to = &waiting[waiting_count++];
		memset(to, 0, sizeof(*to));
		snprintf(to->channel_id, sizeof(to->channel_id), "%s", channel_id);
		snprintf(to->video_id, sizeof(to->video_id), "%s", video_id);
		snprintf(to->title, sizeof(to->title), "%s", title);
	} else
		return false;
	model_changed = true;
	return true;
}

void YTP_cancelDownload(const char* video_id) {
	const int at = waiting_of(video_id);
	if (at >= 0) {
		memmove(&waiting[at], &waiting[at + 1], sizeof(waiting[0]) * (size_t)(waiting_count - at - 1));
		waiting_count--;
	}
	if (is_on_its_way(video_id)) {
		__atomic_store_n(&download_cancel, true, __ATOMIC_RELEASE);
		signal_download_process();
	}
	model_changed = true;
}

int YTP_waitingCount(void) {
	return waiting_count;
}

bool YTP_getWaiting(int index, YTPWaiting* out) {
	if (index < 0 || index >= waiting_count)
		return false;
	const YTPDownloadRequest* from = &waiting[index];
	memset(out, 0, sizeof(*out));
	snprintf(out->channel_id, sizeof(out->channel_id), "%s", from->channel_id);
	snprintf(out->video_id, sizeof(out->video_id), "%s", from->video_id);
	snprintf(out->title, sizeof(out->title), "%s", from->title);
	out->failed = from->failed;
	out->loading = is_on_its_way(from->video_id);
	out->percent = out->loading ? download_now()->progress_percent : 0;
	return true;
}

bool YTP_getComing(const char* video_id, YTPWaiting* out) {
	return YTP_getWaiting(waiting_of(video_id), out);
}

/* What has ended leaves the line, or stays there as failed; then the next one. */
static void tend_downloads(void) {
	static YTPTaskState before = YTP_TASK_IDLE;
	const YTPStatus* now = download_now();
	pthread_mutex_lock(&dl_mutex);
	const int at = waiting_of(download_request.video_id);
	pthread_mutex_unlock(&dl_mutex);
	if (now->state != before && at >= 0 && before == YTP_TASK_RUNNING) {
		if (now->state == YTP_TASK_DONE) {
			memmove(&waiting[at], &waiting[at + 1], sizeof(waiting[0]) * (size_t)(waiting_count - at - 1));
			waiting_count--;
		} else if (now->state == YTP_TASK_ERROR)
			waiting[at].failed = true;
	}
	model_changed |= now->state != before;
	before = now->state;
	if (now->state == YTP_TASK_RUNNING || now->state == YTP_TASK_PAUSED || __atomic_load_n(&download_worker_active, __ATOMIC_ACQUIRE))
		return;
	for (int i = 0; i < waiting_count; i++)
		if (!waiting[i].failed) {
			if (start_download_request(&waiting[i]) == 0)
				before = YTP_TASK_RUNNING;
			return;
		}
}

void YTP_setAudioOnly(bool audio_only) {
	if (audio_only) {
		__atomic_store_n(&download_resume_requested, false, __ATOMIC_RELEASE);
		__atomic_store_n(&download_pause_requested, true, __ATOMIC_RELEASE);
		__atomic_store_n(&download_cancel, true, __ATOMIC_RELEASE);
		if (YTP_isDownloading() || __atomic_load_n(&download_worker_active, __ATOMIC_ACQUIRE))
			signal_download_process();
		return;
	}
	/* Do not clear pause/cancel while the detached worker is still unwinding;
	 * otherwise it could turn a screen-off cancellation into a terminal error.
	 * The worker observes this request and restarts the same episode. */
	__atomic_store_n(&download_resume_requested, true, __ATOMIC_RELEASE);
	YTPTaskState state = download_now()->state;
	if (state == YTP_TASK_PAUSED &&
		__atomic_load_n(&download_pause_requested, __ATOMIC_ACQUIRE)) {
		__atomic_store_n(&download_pause_requested, false, __ATOMIC_RELEASE);
		__atomic_store_n(&download_resume_requested, false, __ATOMIC_RELEASE);
		__atomic_store_n(&download_cancel, false, __ATOMIC_RELEASE);
		resume_download_request();
	} else if (state != YTP_TASK_RUNNING) {
		/* Audio-only may have been entered with no YTP download at all. Do not
		 * leave a stale pause latch that would reject a later manual download. */
		__atomic_store_n(&download_pause_requested, false, __ATOMIC_RELEASE);
		__atomic_store_n(&download_resume_requested, false, __ATOMIC_RELEASE);
		__atomic_store_n(&download_cancel, false, __ATOMIC_RELEASE);
	}
}

bool YTP_deleteDownload(const char* channel_id, const char* video_id) {
	static const char* const endings[] = {".m4a", ".opus", ".srt"};
	char path[YTP_MAX_URL + 256];
	if (!channel_id || !video_id || !channel_id[0] || !video_id[0])
		return false;
	for (int i = 0; i < 3; i++) {
		episode_path(channel_id, video_id, endings[i], path, sizeof(path));
		unlink(path);
	}
	model_changed = true;
	return true;
}

static YTDLPResult fetch_with_ytdlp(const char* video_id, const char* dir) {
	// Keep the audio-only route: downloading video just to extract audio is
	// wasteful and unreliable on a handheld.
	char cmd[2048];
	char output_template[YTP_MAX_URL];
	snprintf(output_template, sizeof(output_template), "%s/.dl_%s.%%(ext)s", dir, video_id);
	if (YTDLP_buildAudioDownload(cmd, sizeof(cmd), video_id, output_template, true) != 0)
		return YTDLP_RESULT_SPAWN_FAILED;

	YTDLPResult process_result = YTDLP_watchStart(&download_process, cmd);
	if (process_result != YTDLP_RESULT_OK)
		return YTDLP_RESULT_SPAWN_FAILED;
	pthread_mutex_lock(&download_proc_mutex);
	download_pgid = download_process.pid;
	pthread_mutex_unlock(&download_proc_mutex);

	char line[512];
	for (;;) {
		int line_result = YTDLP_watchReadLine(&download_process, line, sizeof(line), 500);
		if (__atomic_load_n(&download_cancel, __ATOMIC_ACQUIRE)) {
			YTDLP_processCancel(&download_process);
			break;
		}
		if (YTDLP_processElapsedMs(&download_process) >= 15 * 60 * 1000) {
			YTDLP_processTimeout(&download_process);
			break;
		}
		if (line_result < 0)
			break;
		if (line_result == 0)
			continue;
		if (strstr(line, "ERROR")) {
			char* nl = strpbrk(line, "\r\n");
			if (nl)
				*nl = '\0';
			Log_error("ytpodcast: %s\n", line);
		}
		if (strstr(line, "[download]")) {
			char* pct = strchr(line, '%');
			if (pct) {
				char* start = pct - 1;
				while (start > line && (isdigit((unsigned char)*start) || *start == '.'))
					start--;
				start++;
				float percent = 0;
				if (sscanf(start, "%f", &percent) == 1) {
					pthread_mutex_lock(&dl_mutex);
					download_status.progress_percent = percent < 0 ? 0 : percent > 100 ? 100
																					   : (int)percent;
					pthread_mutex_unlock(&dl_mutex);
				}
			}
		}
	}
	pthread_mutex_lock(&download_proc_mutex);
	download_pgid = -1;
	pthread_mutex_unlock(&download_proc_mutex);
	return YTDLP_watchFinish(&download_process);
}

static bool run_download_job(YTPDownloadRequest request) {
	Thread_inBackground();
	// Background network I/O, not latency-critical — let the scheduler favor
	// the audio decode/render threads under contention.
	SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
	char channel_id[YTP_ID_LEN];
	char video_id[YTP_ID_LEN];
	snprintf(channel_id, sizeof(channel_id), "%s", request.channel_id);
	snprintf(video_id, sizeof(video_id), "%s", request.video_id);

	char dir[512];
	channel_dir(channel_id, dir, sizeof(dir));
	mkdir_recursive(dir);

	char out_file[YTP_MAX_URL];
	char tmp_file[YTP_MAX_URL];
	episode_path(channel_id, video_id, ".m4a", out_file, sizeof(out_file));
	snprintf(tmp_file, sizeof(tmp_file), "%s/.dl_%s.m4a", dir, video_id);

	if (access(out_file, F_OK) == 0) {
		download_set_state(YTP_TASK_DONE, NULL);
		return false;
	}

	char srt_file[YTP_MAX_URL];
	episode_path(channel_id, video_id, ".srt", srt_file, sizeof(srt_file));
	__atomic_store_n(&fetched_percent, 0, __ATOMIC_RELAXED);
	const SaveSong here = {.id = video_id, .path = tmp_file, .captions = srt_file, .language = "vi", .percent = &fetched_percent, .should_stop = &download_cancel};
	const bool saved = SaveSong_run(&here);
	YTDLPResult process_result = YTDLP_RESULT_OK;
	if (!saved && !__atomic_load_n(&download_cancel, __ATOMIC_ACQUIRE)) {
		__atomic_store_n(&fetched_percent, 0, __ATOMIC_RELAXED);
		process_result = State_isOnline() ? fetch_with_ytdlp(video_id, dir) : YTDLP_RESULT_EXIT_FAILED;
		if (process_result == YTDLP_RESULT_SPAWN_FAILED) {
			download_failed(&request, dir, YTDLP_resultMessage(process_result));
			return false;
		}
	}

	if (__atomic_load_n(&download_cancel, __ATOMIC_ACQUIRE)) {
		if (__atomic_load_n(&download_pause_requested, __ATOMIC_ACQUIRE)) {
			/* Keep yt-dlp's partial file so its normal --continue behavior can
			 * resume the same episode after wake. */
			download_set_state(YTP_TASK_PAUSED, N_("Paused while the screen is off"));
		} else {
			unlink(tmp_file);
			/* Manual cancellation remains terminal and cleans stale partials. */
			remove_partial_downloads(dir, video_id);
			download_set_state(YTP_TASK_ERROR, N_("Cancelled"));
		}
		if (__atomic_load_n(&download_pause_requested, __ATOMIC_ACQUIRE) &&
			__atomic_load_n(&download_resume_requested, __ATOMIC_ACQUIRE)) {
			__atomic_store_n(&download_pause_requested, false, __ATOMIC_RELEASE);
			__atomic_store_n(&download_resume_requested, false, __ATOMIC_RELEASE);
			return true;
		}
		return false;
	}
	if (process_result == YTDLP_RESULT_TIMEOUT) {
		unlink(tmp_file);
		download_failed(&request, dir, YTDLP_resultMessage(process_result));
		return false;
	}

	// Success is determined by the finished file: yt-dlp only renames its
	// internal .part to the final name once the download + post-processing
	// complete. Require a sane size to reject truncated leftovers.
	struct stat stbuf;
	bool file_ok = (stat(tmp_file, &stbuf) == 0 && stbuf.st_size > 4096);

	if (file_ok && (process_result == YTDLP_RESULT_OK || process_result == YTDLP_RESULT_EXIT_FAILED)) {
		if (rename(tmp_file, out_file) != 0) {
			download_failed(&request, dir, N_("It could not be saved on the SD card"));
			return false;
		}

		// The audio is safe now — mark it done immediately so the UI updates,
		// then fetch captions as a best-effort extra (a subtitle failure must not
		// undo the successful download).
		download_set_state(YTP_TASK_DONE, NULL);
		News_tell(N_("Saved: %s"), request.title);

		// Captions: separate yt-dlp pass (Vietnamese > English), converted to
		// SRT, then keep the best one as "<video_id>.srt".
		char sub_cmd[1600], subtitle_template[YTP_MAX_URL];
		bool caption_pass_allowed = false;
		snprintf(subtitle_template, sizeof(subtitle_template), "%s/sub_%s.%%(ext)s", dir, video_id);
		if (!saved && YTDLP_buildCaptions(sub_cmd, sizeof(sub_cmd), video_id, subtitle_template) == 0) {
			uint32_t caption_generation = Dark_count();
			if (Dark_notSince(caption_generation)) {
				caption_pass_allowed = true;
				YTDLP_run(sub_cmd, 90, Dark_flag());
			}
			/* Caption post-processing is optional too.  Avoid spawning a shell after
			 * screen-off if the yt-dlp pass was cancelled at the lifecycle boundary. */
			caption_pass_allowed = caption_pass_allowed &&
								   Dark_notSince(caption_generation);
		}

		if (caption_pass_allowed)
			finalize_captions(dir, video_id);
	} else {
		unlink(tmp_file);
		remove_partial_downloads(dir, video_id);
		download_failed(&request, dir, YTDLP_resultMessage(process_result));
	}
	return false;
}

static void* download_thread(void* arg) {
	YTPDownloadRequest request = *(YTPDownloadRequest*)arg;
	free(arg);
	Awake_hold(true);
	bool resume = run_download_job(request);
	Awake_hold(false);
	__atomic_store_n(&download_worker_active, false, __ATOMIC_RELEASE);
	if (resume)
		resume_download_request();
	return NULL;
}

// ============================================================================
// Lifecycle
// ============================================================================

int YTP_init(void) {
	if (initialized)
		return 0;
	(void)YTDLP_init(); /* only for downloads */
	snprintf(data_dir, sizeof(data_dir), "%s", YTP_DATA_DIR);
	snprintf(subs_file, sizeof(subs_file), "%s/subscriptions.json", data_dir);
	snprintf(progress_file, sizeof(progress_file), "%s/progress.json", data_dir);
	snprintf(continue_file, sizeof(continue_file), "%s/continue.json", data_dir);
	snprintf(download_root, sizeof(download_root), "%s/dl", data_dir);
	mkdir_recursive(download_root);
	char thumbs_dir[600];
	snprintf(thumbs_dir, sizeof(thumbs_dir), "%s/thumbs", data_dir);
	mkdir_recursive(thumbs_dir);
	load_subscriptions();
	load_continue();
	initialized = true;
	return 0;
}

void YTP_cleanup(void) {
	if (!initialized)
		return;
	waiting_count = 0;
	__atomic_store_n(&download_cancel, true, __ATOMIC_RELEASE);
	signal_download_process();
	initialized = false;
}

void YTP_update(void) {
	if (!Dark_is() && initialized)
		tend_downloads();
}

bool YTP_pollChanged(void) {
	static int percent;
	const int now = YTP_isDownloading() ? download_now()->progress_percent : -1;
	const bool changed = model_changed || now != percent;
	model_changed = false;
	percent = now;
	return changed;
}
