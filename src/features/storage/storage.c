#include "storage.h"

#include <ftw.h>
#include <pthread.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include "platform/platform.h"
#include "page.h"
#include "nxui/app/ui_language.h"

static const char* root_for(StorageCategory category) {
	switch (category) {
	case STORAGE_YOUTUBE:
		return APP_DATA "/ytpodcast/dl";
	case STORAGE_PODCAST:
		return CARD_PATH "/Podcasts";
	case STORAGE_MUSIC:
		return CARD_PATH "/Music";
	default:
		return NULL;
	}
}

const char* Storage_name(StorageCategory category) {
	switch (category) {
	case STORAGE_YOUTUBE:
		return N_("YouTube downloads");
	case STORAGE_PODCAST:
		return N_("Podcast downloads");
	case STORAGE_MUSIC:
		return N_("Music library");
	default:
		return "";
	}
}

static __thread long size_total;
static __thread bool size_optional;
static __thread uint32_t size_lifecycle;
static int size_callback(const char* path, const struct stat* st, int type, struct FTW* ftw) {
	(void)path;
	(void)ftw;
	if (size_optional && !Dark_notSince(size_lifecycle))
		return 1;
	if (type == FTW_F)
		size_total += (long)st->st_size;
	return 0;
}

long Storage_size(StorageCategory category) {
	const char* root = root_for(category);
	if (!root)
		return -1;
	size_total = 0;
	if (nftw(root, size_callback, 16, FTW_PHYS) != 0)
		return 0;
	return size_total;
}

static pthread_mutex_t sizes_lock = PTHREAD_MUTEX_INITIALIZER;
static long cached_sizes[STORAGE_COUNT] = {-1, -1, -1};
static unsigned sizes_generation;
static bool sizes_active, sizes_changed, sizes_pending, sizes_suspended;
static void start_sizes_locked(void);

static void* scan_sizes(void* arg) {
	(void)arg;
	Thread_inBackground();
	SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
	for (;;) {
		pthread_mutex_lock(&sizes_lock);
		if (sizes_suspended) {
			sizes_active = false;
			pthread_mutex_unlock(&sizes_lock);
			return NULL;
		}
		unsigned generation = sizes_generation;
		pthread_mutex_unlock(&sizes_lock);
		size_optional = true;
		size_lifecycle = Dark_count();
		long values[STORAGE_COUNT];
		bool complete = true;
		for (int i = 0; i < STORAGE_COUNT; i++) {
			if (!Dark_notSince(size_lifecycle)) {
				complete = false;
				break;
			}
			values[i] = Storage_size((StorageCategory)i);
		}
		pthread_mutex_lock(&sizes_lock);
		if (sizes_suspended) {
			sizes_active = false;
			pthread_mutex_unlock(&sizes_lock);
			return NULL;
		}
		if (!complete || generation != sizes_generation ||
			!Dark_notSince(size_lifecycle)) {
			pthread_mutex_unlock(&sizes_lock);
			usleep(50000);
			continue;
		}
		for (int i = 0; i < STORAGE_COUNT; i++)
			cached_sizes[i] = values[i];
		sizes_changed = true;
		sizes_pending = false;
		sizes_active = false;
		pthread_mutex_unlock(&sizes_lock);
		return NULL;
	}
}

static void start_sizes_locked(void) {
	if (sizes_pending && !sizes_active && !sizes_suspended) {
		pthread_t thread;
		sizes_active = true;
		if (pthread_create(&thread, NULL, scan_sizes, NULL) == 0)
			pthread_detach(thread);
		else
			sizes_active = false;
	}
}

void Storage_refreshSizes(void) {
	pthread_mutex_lock(&sizes_lock);
	sizes_generation++;
	sizes_pending = true;
	start_sizes_locked();
	pthread_mutex_unlock(&sizes_lock);
}

void Storage_setAudioOnly(bool audio_only) {
	pthread_mutex_lock(&sizes_lock);
	sizes_suspended = audio_only;
	if (!audio_only)
		start_sizes_locked();
	pthread_mutex_unlock(&sizes_lock);
}

bool Storage_pollSizes(void) {
	pthread_mutex_lock(&sizes_lock);
	bool changed = sizes_changed;
	sizes_changed = false;
	pthread_mutex_unlock(&sizes_lock);
	return changed;
}

long Storage_cachedSize(StorageCategory category) {
	if (category < 0 || category >= STORAGE_COUNT)
		return -1;
	pthread_mutex_lock(&sizes_lock);
	long value = cached_sizes[category];
	pthread_mutex_unlock(&sizes_lock);
	return value;
}

void Storage_formatSize(long bytes, char* out, int n) {
	if (bytes < 0)
		snprintf(out, n, "--");
	else if (bytes < 1024L)
		snprintf(out, n, "%ld B", bytes);
	else if (bytes < 1024L * 1024L)
		snprintf(out, n, "%.0f KB", bytes / 1024.0);
	else if (bytes < 1024L * 1024L * 1024L)
		snprintf(out, n, "%.1f MB", bytes / (1024.0 * 1024.0));
	else
		snprintf(out, n, "%.2f GB", bytes / (1024.0 * 1024.0 * 1024.0));
}

static int clear_callback(const char* path, const struct stat* st, int type, struct FTW* ftw) {
	(void)st;
	// Preserve the fixed category root. FTW_DEPTH ensures children are gone first.
	if (ftw->level == 0)
		return 0;
	if (type == FTW_F || type == FTW_SL || type == FTW_SLN)
		return unlink(path);
	if (type == FTW_DP)
		return rmdir(path);
	return 0;
}

int Storage_clear(StorageCategory category) {
	const char* root = root_for(category);
	if (!root)
		return -1;
	return nftw(root, clear_callback, 16, FTW_DEPTH | FTW_PHYS);
}
