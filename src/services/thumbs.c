#include "thumbs.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <SDL2/SDL.h>

#include "platform/platform.h"
#include "covers.h"
#include "nxnet/wifi_power.h"

#define WAITING 16 /* more than a page shows */
#define ARRIVED 16
#define FAILED 64
#define SIDE_MAX 4096

typedef struct {
	char path[512], url[1024];
} Wanted;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static pthread_t worker;
static bool running, quitting, dark;
static volatile bool stop;			  /* what is being fetched */
static Wanted waiting[WAITING], busy; /* the last question is the first to be answered */
static int waiting_count;
static bool has_busy;
static char arrived[ARRIVED][sizeof(((Wanted*)0)->path)];
static int arrived_count;
static uint64_t failed[FAILED]; /* addresses */
static int failed_count;

static uint64_t hash_of(const char* text) {
	uint64_t h = 0xcbf29ce484222325ull;
	for (; *text; text++)
		h = (h ^ (uint8_t)*text) * 0x100000001b3ull;
	return h;
}

/* ------------------------------------------------------------- the thread */

/* A server that is in trouble answers with a page of text, and a broken connection with
 * half a picture: neither may take the picture's place for good. */
static bool is_whole_picture(const char* path) {
	uint8_t head[12] = {0}, tail[256];
	int w = 0, h = 0;
	FILE* f = fopen(path, "rb");
	if (!f)
		return false;
	bool ok = fread(head, 1, sizeof(head), f) == sizeof(head) && fseek(f, 0, SEEK_END) == 0;
	const long size = ftell(f);
	ok = ok && size > 0;
	const size_t last = !ok ? 0 : size < (long)sizeof(tail) ? (size_t)size
															: sizeof(tail);
	ok = ok && fseek(f, size - (long)last, SEEK_SET) == 0 && fread(tail, 1, last, f) == last;
	fclose(f);
	if (ok && head[0] == 0xFF && head[1] == 0xD8) {
		/* its end mark, which its compressed pixels never contain; some have a few bytes more */
		size_t i = 0;
		while (i + 1 < last && !(tail[i] == 0xFF && tail[i + 1] == 0xD9))
			i++;
		ok = i + 1 < last;
	} else if (ok && !memcmp(head, "\x89PNG", 4))
		ok = !memcmp(tail + last - 4, "\xAE\x42\x60\x82", 4);
	else if (ok && !memcmp(head, "RIFF", 4))
		ok = (uint64_t)(head[4] | head[5] << 8 | head[6] << 16 | (uint32_t)head[7] << 24) + 8u <= (uint64_t)size;
	return ok && Picture_sizeOf(path, &w, &h) && w > 0 && h > 0 && w <= SIDE_MAX && h <= SIDE_MAX;
}

static void make_folders(const char* path) {
	char folder[sizeof(((Wanted*)0)->path)];
	snprintf(folder, sizeof(folder), "%s", path);
	for (char* p = folder + 1; (p = strchr(p, '/')) != NULL; p++) {
		*p = '\0';
		(void)mkdir(folder, 0755);
		*p = '/';
	}
}

static bool fetch(const Wanted* w) {
	char part[sizeof(w->path) + 8];
	snprintf(part, sizeof(part), "%s.part", w->path);
	make_folders(w->path);
	const bool ok = File_fetch(w->url, part, &stop) && is_whole_picture(part) &&
					rename(part, w->path) == 0;
	if (!ok)
		unlink(part);
	return ok;
}

static void* worker_main(void* unused) {
	(void)unused;
	Thread_inBackground();
	SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
	bool hurries = false; /* somebody looks at a page without its pictures */
	pthread_mutex_lock(&lock);
	while (!quitting) {
		const bool idle = dark || waiting_count == 0;
		if (hurries == idle)
			WifiPower_hurry(hurries = !idle);
		if (idle) {
			pthread_cond_wait(&wake, &lock);
			continue;
		}
		busy = waiting[--waiting_count];
		has_busy = true;
		__atomic_store_n(&stop, false, __ATOMIC_RELEASE);
		pthread_mutex_unlock(&lock);
		const bool ok = fetch(&busy);
		pthread_mutex_lock(&lock);
		has_busy = false;
		if (ok) {
			if (arrived_count == ARRIVED)
				memmove(arrived[0], arrived[1], sizeof(arrived[0]) * (size_t)--arrived_count);
			snprintf(arrived[arrived_count++], sizeof(arrived[0]), "%s", busy.path);
		} else if (!__atomic_load_n(&stop, __ATOMIC_ACQUIRE)) {
			failed[failed_count++ % FAILED] = hash_of(busy.url);
		}
	}
	pthread_mutex_unlock(&lock);
	if (hurries)
		WifiPower_hurry(false);
	return NULL;
}

/* ------------------------------------------------------------- the page */

static void ask(const char* path, const char* url) {
	const uint64_t hash = hash_of(url);
	if (!path[0] || !url[0] || strlen(path) >= sizeof(busy.path) || strlen(url) >= sizeof(busy.url))
		return;
	pthread_mutex_lock(&lock);
	bool known = dark || (has_busy && !strcmp(busy.path, path));
	for (int i = 0; i < waiting_count; i++)
		known = known || !strcmp(waiting[i].path, path);
	for (int i = 0; i < arrived_count; i++)
		known = known || !strcmp(arrived[i], path);
	for (int i = 0; i < FAILED && i < failed_count; i++)
		known = known || failed[i] == hash;
	if (!known) {
		if (waiting_count == WAITING) /* the oldest one has long been scrolled away */
			memmove(&waiting[0], &waiting[1], sizeof(waiting[0]) * (size_t)--waiting_count);
		Wanted* w = &waiting[waiting_count++];
		snprintf(w->path, sizeof(w->path), "%s", path);
		snprintf(w->url, sizeof(w->url), "%s", url);
		if (!running) {
			quitting = false;
			running = pthread_create(&worker, NULL, worker_main, NULL) == 0;
		}
		pthread_cond_signal(&wake);
	}
	pthread_mutex_unlock(&lock);
}

struct SDL_Surface* Thumbs_lookEither(const char* path, const char* url, const char* other_path,
									  const char* other_url, int size, int radius) {
	const CoverInfo* info = path && path[0] ? Covers_look(path, size, radius) : NULL;
	if (info && info->image)
		return info->image;
	if (info && url)
		ask(path, url);
	else if (!info && path && path[0])
		return NULL; /* it is being looked for */
	info = other_path && other_path[0] ? Covers_look(other_path, size, radius) : NULL;
	if (info && !info->image && other_url)
		ask(other_path, other_url);
	return info ? info->image : NULL;
}

struct SDL_Surface* Thumbs_look(const char* path, const char* url, int size, int radius) {
	return Thumbs_lookEither(path, url, NULL, NULL, size, radius);
}

void Thumbs_want(const char* path, const char* url) {
	if (path && url && access(path, F_OK) != 0)
		ask(path, url);
}

bool Thumbs_isComing(const char* path) {
	pthread_mutex_lock(&lock);
	bool coming = has_busy && !strcmp(busy.path, path);
	for (int i = 0; i < waiting_count; i++)
		coming = coming || !strcmp(waiting[i].path, path);
	for (int i = 0; i < arrived_count; i++)
		coming = coming || !strcmp(arrived[i], path);
	pthread_mutex_unlock(&lock);
	return coming;
}

bool Thumbs_poll(void) {
	char files[ARRIVED][sizeof(arrived[0])];
	pthread_mutex_lock(&lock);
	const int count = arrived_count;
	memcpy(files, arrived, sizeof(files[0]) * (size_t)count);
	arrived_count = 0;
	pthread_mutex_unlock(&lock);
	for (int i = 0; i < count; i++)
		Covers_forgetFile(files[i]);
	return Covers_poll() || count > 0;
}

void Thumbs_retry(void) {
	pthread_mutex_lock(&lock);
	failed_count = 0;
	pthread_mutex_unlock(&lock);
}

void Thumbs_setAudioOnly(bool audio_only) {
	pthread_mutex_lock(&lock);
	dark = audio_only;
	if (audio_only) {
		__atomic_store_n(&stop, true, __ATOMIC_RELEASE);
		waiting_count = 0; /* the page asks again when it is painted */
	}
	pthread_cond_signal(&wake);
	pthread_mutex_unlock(&lock);
}

void Thumbs_quit(void) {
	pthread_mutex_lock(&lock);
	const bool was_running = running;
	quitting = true;
	__atomic_store_n(&stop, true, __ATOMIC_RELEASE);
	running = false;
	waiting_count = 0;
	pthread_cond_signal(&wake);
	pthread_mutex_unlock(&lock);
	if (was_running)
		pthread_join(worker, NULL);
}
