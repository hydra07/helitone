#include "downloader.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "platform/platform.h"
#include "page.h"
#include "news.h"
#include "save_song.h"
#include "yt_dlp.h"
#include "nxui/app/ui_language.h"

#define DOWNLOAD_DIR DOWNLOADER_FOLDER
#define DOWNLOAD_TIMEOUT_MS (20 * 60 * 1000)
#define ON_CARD_MAX 512
#define QUEUE_FILE APP_DATA "/youtube_queue.txt"

static DownloaderItem queue[DOWNLOADER_MAX_QUEUE];
static int queue_count;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t save_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile bool initialized;
static volatile bool download_running;
static volatile bool download_shutdown;
static volatile bool download_pause_requested;
static volatile bool download_resume_requested;
static volatile bool download_cancel_current;
static char removing_id[DOWNLOADER_VIDEO_ID_LEN]; /* the user took it out while it was downloaded */
static char on_card[ON_CARD_MAX][DOWNLOADER_VIDEO_ID_LEN];
static int on_card_count;

static void save_queue(void);
static void start_download(void);

/* Files are named "Title [id].m4a". */
static bool id_of_file(const char* name, char* id) {
	const char *end = strrchr(name, ']'), *begin = strrchr(name, '[');
	if (name[0] == '.' || !end || !begin || begin > end || strcmp(end, "].m4a") != 0 ||
		end - begin - 1 >= DOWNLOADER_VIDEO_ID_LEN)
		return false;
	snprintf(id, DOWNLOADER_VIDEO_ID_LEN, "%.*s", (int)(end - begin - 1), begin + 1);
	return id[0] != '\0';
}

static void read_card(void) {
	DIR* d = opendir(DOWNLOAD_DIR);
	struct dirent* e;
	char id[DOWNLOADER_VIDEO_ID_LEN];
	pthread_mutex_lock(&lock);
	on_card_count = 0;
	while (d && (e = readdir(d)) != NULL && on_card_count < ON_CARD_MAX)
		if (id_of_file(e->d_name, id))
			snprintf(on_card[on_card_count++], sizeof(on_card[0]), "%s", id);
	pthread_mutex_unlock(&lock);
	if (d)
		closedir(d);
}

int Downloader_countOnCard(void) {
	pthread_mutex_lock(&lock);
	const int count = on_card_count;
	pthread_mutex_unlock(&lock);
	return count;
}

bool Downloader_fileOf(const char* video_id, char* path, size_t size) {
	bool known = false;
	pthread_mutex_lock(&lock);
	for (int i = 0; i < on_card_count && !known; i++)
		known = strcmp(on_card[i], video_id) == 0;
	pthread_mutex_unlock(&lock);
	if (!known || !path)
		return known;
	DIR* d = opendir(DOWNLOAD_DIR);
	struct dirent* e;
	char id[DOWNLOADER_VIDEO_ID_LEN];
	known = false;
	while (d && !known && (e = readdir(d)) != NULL)
		if (id_of_file(e->d_name, id) && strcmp(id, video_id) == 0) {
			snprintf(path, size, "%s/%s", DOWNLOAD_DIR, e->d_name);
			known = true;
		}
	if (d)
		closedir(d);
	return known;
}

static bool has_pending_downloads(void) {
	bool pending = false;
	pthread_mutex_lock(&lock);
	for (int i = 0; i < queue_count; i++) {
		if (queue[i].state == DOWNLOADER_PENDING) {
			pending = true;
			break;
		}
	}
	pthread_mutex_unlock(&lock);
	return pending;
}

static bool valid_id(const char* id) {
	if (!id || !id[0] || strlen(id) >= DOWNLOADER_VIDEO_ID_LEN)
		return false;
	for (const char* p = id; *p; p++)
		if (!isalnum((unsigned char)*p) && *p != '-' && *p != '_')
			return false;
	return true;
}

static void clean_title(const char* in, char* out, size_t n) {
	size_t j = 0;
	for (size_t i = 0; in[i] && j + 1 < n; i++) {
		unsigned char c = (unsigned char)in[i];
		if (c >= 0x80 || isalnum(c) || strchr(" ._-()[]!,'", c))
			out[j++] = (char)c;
	}
	while (j && out[j - 1] == ' ')
		j--;
	out[j] = '\0';
	if (!out[0])
		snprintf(out, n, "download");
}

static void load_queue(void) {
	FILE* f = fopen(QUEUE_FILE, "r");
	if (!f)
		return;
	char line[512];
	while (queue_count < DOWNLOADER_MAX_QUEUE && fgets(line, sizeof(line), f)) {
		char* sep = strchr(line, '|');
		if (!sep)
			continue;
		*sep++ = '\0';
		char* nl = strchr(sep, '\n');
		if (nl)
			*nl = '\0';
		if (!valid_id(line) || !sep[0])
			continue;
		snprintf(queue[queue_count].video_id, sizeof(queue[queue_count].video_id), "%s", line);
		snprintf(queue[queue_count].title, sizeof(queue[queue_count].title), "%s", sep);
		queue[queue_count++].state = DOWNLOADER_PENDING;
	}
	fclose(f);
}

static void save_queue(void) {
	/* Serialize writers, but keep disk latency out of the UI snapshot lock. */
	pthread_mutex_lock(&save_lock);
	pthread_mutex_lock(&lock);
	int count = queue_count;
	DownloaderItem* snapshot = count ? malloc((size_t)count * sizeof(*snapshot)) : NULL;
	if (count && !snapshot) {
		pthread_mutex_unlock(&lock);
		pthread_mutex_unlock(&save_lock);
		return;
	}
	if (count)
		memcpy(snapshot, queue, (size_t)count * sizeof(*snapshot));
	pthread_mutex_unlock(&lock);
	FILE* f = fopen(QUEUE_FILE ".tmp", "w");
	if (f) {
		bool saved = true;
		for (int i = 0; i < count; i++) {
			/* A process exit can interrupt an active yt-dlp worker. Persist the
			 * item as pending so the next init can resume/retry it instead of
			 * silently dropping the queue entry. */
			if (fprintf(f, "%s|%s\n", snapshot[i].video_id, snapshot[i].title) < 0)
				saved = false;
		}
		if (fclose(f) != 0)
			saved = false;
		if (saved)
			rename(QUEUE_FILE ".tmp", QUEUE_FILE);
		unlink(QUEUE_FILE ".tmp");
	}
	free(snapshot);
	pthread_mutex_unlock(&save_lock);
}

static void cleanup_partials(const char* id) {
	DIR* d = opendir(DOWNLOAD_DIR);
	if (!d)
		return;
	char prefix[DOWNLOADER_VIDEO_ID_LEN + 8];
	snprintf(prefix, sizeof(prefix), ".nx-%s.", id);
	size_t plen = strlen(prefix);
	struct dirent* e;
	while ((e = readdir(d)) != NULL) {
		if (strncmp(e->d_name, prefix, plen) == 0) {
			char full[768];
			snprintf(full, sizeof(full), "%s/%s", DOWNLOAD_DIR, e->d_name);
			unlink(full);
		}
	}
	closedir(d);
}

static volatile int fetched_percent; /* of the one that is fetched (save_song.h) */

static void set_progress(const char* id, int percent) {
	pthread_mutex_lock(&lock);
	for (int i = 0; i < queue_count; i++)
		if (strcmp(queue[i].video_id, id) == 0)
			queue[i].progress_percent = percent;
	pthread_mutex_unlock(&lock);
}

/* "[download]  42.3% of 3.10MiB ..." */
static int percent_in(const char* line) {
	const char* sign = strstr(line, "[download]") ? strchr(line, '%') : NULL;
	if (!sign)
		return -1;
	const char* begin = sign;
	while (begin > line && (isdigit((unsigned char)begin[-1]) || begin[-1] == '.'))
		begin--;
	const int percent = begin < sign ? atoi(begin) : -1;
	return percent > 100 ? 100 : percent;
}

/* By the app itself, or out of its memory; what it cannot get so, by yt-dlp, which knows more of YouTube's ways, but is
 * a whole Python that has to be unpacked and started first. */
static bool fetch_song(const char* id, const char* path, const char* template_path) {
	__atomic_store_n(&fetched_percent, 0, __ATOMIC_RELAXED);
	const SaveSong job = {.id = id, .path = path, .percent = &fetched_percent, .should_stop = &download_cancel_current};
	if (SaveSong_run(&job))
		return true;
	if (__atomic_load_n(&download_cancel_current, __ATOMIC_ACQUIRE) || !State_isOnline())
		return false;
	__atomic_store_n(&fetched_percent, 0, __ATOMIC_RELAXED);
	char cmd[2048], line[512];
	YTDLPProcess process;
	if (YTDLP_buildAudioDownload(cmd, sizeof(cmd), id, template_path, true) != 0 ||
		YTDLP_watchStart(&process, cmd) != YTDLP_RESULT_OK)
		return false;
	for (int more; (more = YTDLP_watchReadLine(&process, line, sizeof(line), 500)) >= 0;) {
		if (__atomic_load_n(&download_cancel_current, __ATOMIC_ACQUIRE)) {
			YTDLP_processCancel(&process);
			break;
		}
		if (YTDLP_processElapsedMs(&process) >= DOWNLOAD_TIMEOUT_MS) {
			YTDLP_processTimeout(&process);
			break;
		}
		const int percent = more > 0 ? percent_in(line) : -1;
		if (percent >= 0)
			set_progress(id, percent);
	}
	return YTDLP_watchFinish(&process) == YTDLP_RESULT_OK;
}

static void* download_worker(void* arg) {
	(void)arg;
	/* The worker is created from a visible UI thread in some routes. Its
	 * affinity must not follow that thread onto the performance cluster. */
	Thread_inBackground();
	SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
	Awake_hold(true);
	bool offline = false;
	while (!offline && !__atomic_load_n(&download_shutdown, __ATOMIC_ACQUIRE) &&
		   !__atomic_load_n(&download_pause_requested, __ATOMIC_ACQUIRE)) {
		int index = -1;
		char id[DOWNLOADER_VIDEO_ID_LEN], title[DOWNLOADER_TITLE_LEN];
		pthread_mutex_lock(&lock);
		for (int i = 0; i < queue_count; i++)
			if (queue[i].state == DOWNLOADER_PENDING) {
				index = i;
				break;
			}
		if (index >= 0) {
			queue[index].state = DOWNLOADER_DOWNLOADING;
			queue[index].progress_percent = 0;
			snprintf(id, sizeof(id), "%s", queue[index].video_id);
			snprintf(title, sizeof(title), "%s", queue[index].title);
		}
		pthread_mutex_unlock(&lock);
		if (index < 0)
			break;

		char safe[128], template_path[768], final_path[768];
		clean_title(title, safe, sizeof(safe));
		snprintf(template_path, sizeof(template_path), DOWNLOAD_DIR "/.nx-%s.%%(ext)s", id);
		snprintf(final_path, sizeof(final_path), DOWNLOAD_DIR "/%s [%s].m4a", safe, id);
		/* not before there is something to put in it: the library would show an empty folder */
		mkdir(CARD_PATH "/Music", 0755);
		mkdir(DOWNLOAD_DIR, 0755);
		char temp_path[768];
		snprintf(temp_path, sizeof(temp_path), DOWNLOAD_DIR "/.nx-%s.m4a", id);
		bool ok = access(final_path, F_OK) == 0 || fetch_song(id, temp_path, template_path);
		bool paused = __atomic_load_n(&download_pause_requested, __ATOMIC_ACQUIRE);
		bool shutting_down = __atomic_load_n(&download_shutdown, __ATOMIC_ACQUIRE);
		if (ok && !paused && !shutting_down && access(final_path, F_OK) != 0)
			ok = rename(temp_path, final_path) == 0;
		if (!ok && !paused && !shutting_down)
			cleanup_partials(id);

		pthread_mutex_lock(&lock);
		const bool removed = strcmp(removing_id, id) == 0;
		if (removed) {
			removing_id[0] = '\0';
			__atomic_store_n(&download_cancel_current, false, __ATOMIC_RELEASE);
		}
		/* Earlier rows can be removed while this job runs: resolve the stable ID. */
		index = -1;
		for (int i = 0; i < queue_count; i++)
			if (strcmp(queue[i].video_id, id) == 0) {
				index = i;
				break;
			}
		if (index >= 0) {
			if (removed && !ok) {
				memmove(&queue[index], &queue[index + 1], sizeof(queue[0]) * (queue_count - index - 1));
				queue_count--;
			} else if (paused || shutting_down) {
				/* A screen-off/app-exit cancellation is resumable, not a provider
				 * failure. Keep the item pending for the next worker. */
				queue[index].state = DOWNLOADER_PENDING;
			} else if (ok) {
				memmove(&queue[index], &queue[index + 1], sizeof(queue[0]) * (queue_count - index - 1));
				queue_count--;
				News_tell(N_("Saved: %s"), title);
				if (on_card_count < ON_CARD_MAX)
					snprintf(on_card[on_card_count++], sizeof(on_card[0]), "%s", id);
			} else {
				/* The others would fare no better without a network: they wait. */
				offline = !State_isOnline();
				queue[index].state = offline ? DOWNLOADER_PENDING : DOWNLOADER_FAILED;
				News_notDownloaded(title, DOWNLOAD_DIR);
			}
		}
		pthread_mutex_unlock(&lock);
		save_queue();
	}
	Awake_hold(false);
	__atomic_store_n(&download_running, false, __ATOMIC_RELEASE);
	if (__atomic_load_n(&download_resume_requested, __ATOMIC_ACQUIRE) &&
		!__atomic_load_n(&download_shutdown, __ATOMIC_ACQUIRE)) {
		__atomic_store_n(&download_pause_requested, false, __ATOMIC_RELEASE);
		__atomic_store_n(&download_resume_requested, false, __ATOMIC_RELEASE);
		__atomic_store_n(&download_cancel_current, false, __ATOMIC_RELEASE);
	}
	if (!offline && !__atomic_load_n(&download_shutdown, __ATOMIC_ACQUIRE) &&
		!__atomic_load_n(&download_pause_requested, __ATOMIC_ACQUIRE) &&
		has_pending_downloads())
		start_download();
	return NULL;
}

int Downloader_init(void) {
	if (initialized) {
		read_card(); /* files may have come and gone */
		if (State_isOnline())
			start_download();
		return 0;
	}
	const bool usable = YTDLP_init();
	mkdir(APP_DATA, 0755);
	load_queue();
	read_card();
	__atomic_store_n(&download_shutdown, false, __ATOMIC_RELEASE);
	__atomic_store_n(&download_pause_requested, false, __ATOMIC_RELEASE);
	__atomic_store_n(&download_resume_requested, false, __ATOMIC_RELEASE);
	__atomic_store_n(&download_cancel_current, false, __ATOMIC_RELEASE);
	initialized = true;
	if (usable && State_isOnline())
		start_download();
	return 0;
}

void Downloader_cleanup(void) {
	__atomic_store_n(&download_shutdown, true, __ATOMIC_RELEASE);
	__atomic_store_n(&download_cancel_current, true, __ATOMIC_RELEASE);
	save_queue();
}
bool Downloader_isAvailable(void) {
	return YTDLP_isAvailable();
}
bool Downloader_isRunning(void) {
	return __atomic_load_n(&download_running, __ATOMIC_ACQUIRE);
}

static void start_download(void) {
	if (__atomic_load_n(&download_running, __ATOMIC_ACQUIRE) ||
		__atomic_load_n(&download_shutdown, __ATOMIC_ACQUIRE) ||
		__atomic_load_n(&download_pause_requested, __ATOMIC_ACQUIRE) ||
		!has_pending_downloads())
		return;
	bool expected = false;
	if (!__atomic_compare_exchange_n(&download_running, &expected, true, false,
									 __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
		return;
	__atomic_store_n(&download_cancel_current, false, __ATOMIC_RELEASE);
	pthread_t thread;
	if (pthread_create(&thread, NULL, download_worker, NULL) == 0)
		pthread_detach(thread);
	else
		__atomic_store_n(&download_running, false, __ATOMIC_RELEASE);
}

int Downloader_queueAdd(const char* id, const char* title) {
	if (!valid_id(id) || !title || !title[0])
		return -1;
	pthread_mutex_lock(&lock);
	for (int i = 0; i < queue_count; i++)
		if (!strcmp(queue[i].video_id, id)) {
			pthread_mutex_unlock(&lock);
			return 0;
		}
	if (queue_count >= DOWNLOADER_MAX_QUEUE) {
		pthread_mutex_unlock(&lock);
		return -1;
	}
	snprintf(queue[queue_count].video_id, sizeof(queue[queue_count].video_id), "%s", id);
	snprintf(queue[queue_count].title, sizeof(queue[queue_count].title), "%s", title);
	queue[queue_count++].state = DOWNLOADER_PENDING;
	pthread_mutex_unlock(&lock);
	save_queue();
	start_download();
	return 1;
}

bool Downloader_queueRemoveId(const char* id) {
	pthread_mutex_lock(&lock);
	int index = -1;
	for (int i = 0; id && i < queue_count; i++)
		if (!strcmp(queue[i].video_id, id)) {
			index = i;
			break;
		}
	if (index >= 0 && queue[index].state == DOWNLOADER_DOWNLOADING) {
		/* the worker takes it out once yt-dlp has let go of it */
		snprintf(removing_id, sizeof(removing_id), "%s", id);
		__atomic_store_n(&download_cancel_current, true, __ATOMIC_RELEASE);
	} else if (index >= 0) {
		memmove(&queue[index], &queue[index + 1], sizeof(queue[0]) * (queue_count - index - 1));
		queue_count--;
	}
	pthread_mutex_unlock(&lock);
	if (index >= 0)
		save_queue();
	return index >= 0;
}
bool Downloader_queueRetry(const char* id) {
	bool found = false;
	pthread_mutex_lock(&lock);
	for (int i = 0; id && i < queue_count; i++)
		if (!strcmp(queue[i].video_id, id) && (queue[i].state == DOWNLOADER_FAILED ||
											   (queue[i].state == DOWNLOADER_PENDING && !Downloader_isRunning()))) {
			queue[i].state = DOWNLOADER_PENDING;
			queue[i].progress_percent = 0;
			found = true;
		}
	pthread_mutex_unlock(&lock);
	if (found)
		start_download();
	return found;
}
DownloaderItem* Downloader_getQueue(int* count) {
	static __thread DownloaderItem snapshot[DOWNLOADER_MAX_QUEUE];
	pthread_mutex_lock(&lock);
	memcpy(snapshot, queue, sizeof(queue[0]) * queue_count);
	const int fetched = __atomic_load_n(&fetched_percent, __ATOMIC_RELAXED);
	for (int i = 0; i < queue_count; i++)
		if (snapshot[i].state == DOWNLOADER_DOWNLOADING && fetched > snapshot[i].progress_percent)
			snapshot[i].progress_percent = fetched;
	if (count)
		*count = queue_count;
	pthread_mutex_unlock(&lock);
	return snapshot;
}

void Downloader_setAudioOnly(bool audio_only) {
	if (audio_only) {
		__atomic_store_n(&download_resume_requested, false, __ATOMIC_RELEASE);
		__atomic_store_n(&download_pause_requested, true, __ATOMIC_RELEASE);
		/* YTDLP_run observes this flag and cancels only its private process
		 * group; the worker above converts the cancellation back to PENDING. */
		__atomic_store_n(&download_cancel_current, true, __ATOMIC_RELEASE);
		return;
	}
	__atomic_store_n(&download_resume_requested, true, __ATOMIC_RELEASE);
	if (__atomic_load_n(&initialized, __ATOMIC_ACQUIRE) &&
		!__atomic_load_n(&download_running, __ATOMIC_ACQUIRE)) {
		__atomic_store_n(&download_pause_requested, false, __ATOMIC_RELEASE);
		__atomic_store_n(&download_resume_requested, false, __ATOMIC_RELEASE);
		__atomic_store_n(&download_cancel_current, false, __ATOMIC_RELEASE);
		start_download();
	}
}
