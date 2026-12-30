#include "ytdlp_updater.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "page.h"
#include "yt_dlp.h"
#include "nxui/app/ui_language.h"

static YtdlpUpdaterStatus status;
static pthread_mutex_t status_mutex = PTHREAD_MUTEX_INITIALIZER;
static volatile bool cancel_requested;
static volatile int fetched; /* of a hundred */

void YtdlpUpdater_init(void) {
	if (!YTDLP_init())
		return;
	char version[32] = "";
	/* Opening Settings must not run a Python/yt-dlp subprocess (15 s timeout).
	 * The bundled manifest is cache-only; an explicit update refreshes version. */
	(void)YTDLP_readVersionManifest(version, sizeof(version));
	pthread_mutex_lock(&status_mutex);
	if (!status.running)
		snprintf(status.version, sizeof(status.version), "%s", version);
	pthread_mutex_unlock(&status_mutex);
}

static void* update_worker(void* arg) {
	uint32_t lifecycle_generation = *(uint32_t*)arg;
	free(arg);
	Thread_inBackground();
	SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
	char cmd[256];
	YtdlpUpdaterStatus completed = {.complete = true};
	Awake_hold(true);
	YTDLPResult result = YTDLP_RESULT_SPAWN_FAILED;
	if (!YTDLP_isAvailable())
		result = YTDLP_fetch(&fetched, &cancel_requested) ? YTDLP_RESULT_OK : YTDLP_RESULT_EXIT_FAILED;
	else if (YTDLP_buildSelfUpdate(cmd, sizeof(cmd)) == 0 &&
			 Dark_notSince(lifecycle_generation))
		result = YTDLP_run(cmd, 180, &cancel_requested);
	if (result == YTDLP_RESULT_OK &&
		Dark_notSince(lifecycle_generation)) {
		if (YTDLP_readVersion(completed.version, sizeof(completed.version)) == 0 &&
			completed.version[0]) {
			YTDLP_writeVersion(completed.version);
		} else {
			completed.version[0] = '\0';
		}
		completed.success = true;
		snprintf(completed.message, sizeof(completed.message),
				 completed.version[0] ? T("yt-dlp is %s") : T("yt-dlp is up to date"),
				 completed.version);
	} else if (!Dark_notSince(lifecycle_generation) ||
			   __atomic_load_n(&cancel_requested, __ATOMIC_ACQUIRE)) {
		snprintf(completed.message, sizeof(completed.message), N_("Paused while the screen is off"));
	} else {
		snprintf(completed.message, sizeof(completed.message), YTDLP_isAvailable() ? N_("yt-dlp could not be updated") : N_("yt-dlp could not be fetched"));
	}
	Awake_hold(false);
	pthread_mutex_lock(&status_mutex);
	if (!completed.version[0])
		snprintf(completed.version, sizeof(completed.version), "%s", status.version);
	status = completed;
	pthread_mutex_unlock(&status_mutex);
	return NULL;
}

const YtdlpUpdaterStatus* YtdlpUpdater_getStatus(void) {
	static __thread YtdlpUpdaterStatus snapshot;
	pthread_mutex_lock(&status_mutex);
	snapshot = status;
	const int percent = __atomic_load_n(&fetched, __ATOMIC_RELAXED);
	if (snapshot.running && percent > 0)
		snprintf(snapshot.message, sizeof(snapshot.message), "%d %%", percent);
	pthread_mutex_unlock(&status_mutex);
	return &snapshot;
}
bool YtdlpUpdater_isRunning(void) {
	return YtdlpUpdater_getStatus()->running;
}
void YtdlpUpdater_setAudioOnly(bool audio_only) {
	/* Do not clear an in-flight job's cancellation on a rapid off/on cycle.
	 * Only admission of a new job resets its cancellation latch. */
	if (audio_only)
		__atomic_store_n(&cancel_requested, true, __ATOMIC_RELEASE);
}

int YtdlpUpdater_start(void) {
	if (Dark_is())
		return -1;
	__atomic_store_n(&fetched, 0, __ATOMIC_RELAXED);
	uint32_t* lifecycle = malloc(sizeof(*lifecycle));
	if (!lifecycle)
		return -1;
	*lifecycle = Dark_count();
	pthread_mutex_lock(&status_mutex);
	if (status.running || !Dark_notSince(*lifecycle)) {
		pthread_mutex_unlock(&status_mutex);
		free(lifecycle);
		return -1;
	}
	status.running = true;
	status.complete = false;
	status.success = false;
	status.message[0] = '\0';
	__atomic_store_n(&cancel_requested, false, __ATOMIC_RELEASE);
	pthread_t thread;
	int result = pthread_create(&thread, NULL, update_worker, lifecycle);
	if (result != 0)
		status.running = false;
	pthread_mutex_unlock(&status_mutex);
	if (result != 0) {
		free(lifecycle);
		return -1;
	}
	pthread_detach(thread);
	return 0;
}
