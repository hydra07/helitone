#include "news.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/statvfs.h>

#include "platform/platform.h"
#include "nxui/app/ui_language.h"

#define MOST 4
#define LINE_MS 3000 /* as long as UIKit_notice shows one */

static struct {
	const char* what;
	char name[128];
} news[MOST];
static int count;
static uint32_t last;
static bool any;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

void News_tell(const char* what, const char* name) {
	pthread_mutex_lock(&lock);
	if (count == MOST) /* the oldest is the least new */
		memmove(&news[0], &news[1], sizeof(news[0]) * (size_t)--count);
	news[count].what = what;
	snprintf(news[count].name, sizeof(news[count].name), "%s", name);
	count++;
	pthread_mutex_unlock(&lock);
}

void News_notDownloaded(const char* name, const char* folder) {
	struct statvfs disk;
	const bool full = statvfs(folder, &disk) == 0 && (uint64_t)disk.f_bavail * disk.f_frsize < 50u << 20;
	News_tell(full ? N_("The SD card is full, not downloaded: %s") : !State_isOnline() ? N_("No Wi-Fi, not downloaded: %s")
																					   : N_("Not downloaded: %s"),
			  name);
}

bool News_take(uint32_t now, char* line, size_t size) {
	if (!__atomic_load_n(&count, __ATOMIC_RELAXED) || (any && now - last < LINE_MS))
		return false;
	pthread_mutex_lock(&lock);
	const bool have = count > 0;
	if (have) {
		snprintf(line, size, T(news[0].what), news[0].name);
		memmove(&news[0], &news[1], sizeof(news[0]) * (size_t)--count);
		last = now;
		any = true;
	}
	pthread_mutex_unlock(&lock);
	return have;
}
