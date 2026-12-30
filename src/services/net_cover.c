#include "net_cover.h"

#include <ctype.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>

#include "platform/platform.h"
#include "nxapi/cover_search.h"
#include "nxapi/youtube_choices.h"
#include "nxnet/job.h"
#include "nxui/app/ui_cover.h"

#define SIDE 512		/* larger than it is ever shown */
#define FILM "youtube:" /* in front of an id, in place of a title */

typedef struct {
	char artist[256], title[256];
	SDL_Surface* picture; /* what came of it */
} Search;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Job* job;							 /* the search that goes on */
static char artist_now[256], title_now[256]; /* what the picture is of, or the search */
static SDL_Surface* picture;
static bool changed, is_dark, waits; /* for the light */

// ------------------------------------------------------------------ in the background

static SDL_Surface* open_picture(const char* path) {
	return UICover_downscaleMax(Picture_load(path), SIDE);
}

/* It is only kept when it is one. */
static SDL_Surface* fetch(const char* url, const char* path, volatile bool* stop) {
	char other[300];
	snprintf(other, sizeof(other), "%s.part", path);
	SDL_Surface* found = File_fetch(url, other, stop) ? open_picture(other) : NULL;
	if (!found || rename(other, path) != 0)
		(void)unlink(other);
	return found;
}

static void search(void* data, volatile bool* stop) {
	Search* s = data;
	char path[200], both[520], url[512];
	snprintf(both, sizeof(both), "%s_%s", s->artist, s->title);
	snprintf(path, sizeof(path), NET_COVERS_FOLDER "/%08x.jpg", Small_hash(both));
	s->picture = open_picture(path);
	if (s->picture || *stop)
		return;
	Folder_make(NET_COVERS_FOLDER);
	const bool film = strncmp(s->title, FILM, strlen(FILM)) == 0;
	/* of a film the largest there is, down to one that all of them have */
	for (int i = 0; film && !s->picture && !*stop && Yt_pictureAt(s->title + strlen(FILM), YT_PICTURE_HUGE, i, url, sizeof(url)); i++)
		s->picture = fetch(url, path, stop);
	if (!film && CoverSearch_find(s->artist, s->title, url, sizeof(url), stop) && !*stop)
		s->picture = fetch(url, path, stop);
}

static void drop(void* data) {
	SDL_FreeSurface(((Search*)data)->picture);
	free(data);
}

// ------------------------------------------------------------------ with the lock

static void begin(void) {
	waits = is_dark;
	Search* s = is_dark ? NULL : calloc(1, sizeof(*s));
	if (!s)
		return;
	snprintf(s->artist, sizeof(s->artist), "%s", artist_now);
	snprintf(s->title, sizeof(s->title), "%s", title_now);
	job = Job_start(search, s, drop);
}

static void set_picture(SDL_Surface* now) {
	changed |= picture || now;
	SDL_FreeSurface(picture);
	picture = now;
}

/* What the search has brought. Nothing: the picture that is still there is the last song's. */
static void collect(void) {
	if (!job || !Job_done(job))
		return;
	Search* s = Job_take(&job);
	if (!s)
		return;
	set_picture(s->picture);
	s->picture = NULL;
	drop(s);
}

// ------------------------------------------------------------------ for all

void NetCover_look(const char* artist, const char* title) {
	if (!artist[0] && !title[0])
		return;
	pthread_mutex_lock(&lock);
	if (strcmp(artist, artist_now) != 0 || strcmp(title, title_now) != 0) {
		Job_leave(&job);
		snprintf(artist_now, sizeof(artist_now), "%s", artist);
		snprintf(title_now, sizeof(title_now), "%s", title);
		begin();
	}
	pthread_mutex_unlock(&lock);
}

void NetCover_lookFilm(const char* id) {
	char title[40];
	snprintf(title, sizeof(title), FILM "%s", id);
	NetCover_look("", title);
}

void NetCover_drop(void) {
	pthread_mutex_lock(&lock);
	Job_leave(&job);
	artist_now[0] = title_now[0] = '\0';
	waits = false;
	set_picture(NULL);
	pthread_mutex_unlock(&lock);
}

bool NetCover_isLooking(void) {
	pthread_mutex_lock(&lock);
	const bool looking = job && !Job_done(job);
	pthread_mutex_unlock(&lock);
	return looking;
}

bool NetCover_poll(void) {
	pthread_mutex_lock(&lock);
	collect();
	const bool now = changed;
	changed = false;
	pthread_mutex_unlock(&lock);
	return now;
}

SDL_Surface* NetCover_hold(void) {
	pthread_mutex_lock(&lock);
	collect();
	return picture;
}

void NetCover_letGo(void) {
	pthread_mutex_unlock(&lock);
}

void NetCover_setDark(bool dark) {
	pthread_mutex_lock(&lock);
	const bool was_looking = job && !Job_done(job);
	is_dark = dark;
	if (dark && was_looking) {
		Job_leave(&job);
		waits = true;
	} else if (!dark && waits)
		begin();
	pthread_mutex_unlock(&lock);
}

bool NetCover_filmOf(const char* path, char id[12]) {
	const char *slash = path ? strrchr(path, '/') : NULL, *open = path ? strrchr(slash ? slash : path, '[') : NULL;
	int length = 0;
	while (open && (isalnum((unsigned char)open[1 + length]) || open[1 + length] == '-' || open[1 + length] == '_'))
		length++;
	if (length != 11 || open[12] != ']')
		return false;
	snprintf(id, 12, "%s", open + 1);
	return true;
}
