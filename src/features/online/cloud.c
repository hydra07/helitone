#include "cloud.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "online_song.h"
#include "nxapi/song_match.h"
#include "nxapi/song_name.h"
#include "nxapi/soundcloud.h"

#define GUEST_FILE APP_DATA "/guest.txt"
#define KNOWN 32
#define A_SONG 720 /* seconds; what is longer is a mix, and a line in its name does not part a singer from a song */
#define SURE 1.8f  /* SongMatch, where nobody knows how long it is */

typedef struct {
	char path[512];
	int seconds;
	bool missed; /* YouTube has not given it ... */
	NetFileFound why;
	char number[ONLINE_SONG_ID]; /* ... and here it is this one; "": not looked for yet */
	bool nowhere;
} Known;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Known known[KNOWN];
static int next_known;

void Cloud_init(void) {
	Sc_setGuestFile(GUEST_FILE);
}

// ------------------------------------------------------------------ which songs

/* "Singer - Song", as many write it there */
static bool split(const char* title, char* singer, size_t singer_size, char* name, size_t name_size) {
	const char* line = strstr(title, " - ");
	if (!line || line == title || !line[3])
		return false;
	snprintf(singer, singer_size, "%.*s", (int)(line - title), title);
	snprintf(name, name_size, "%s", line + 3);
	return true;
}

static bool path_of(const ScSong* song, char* path, size_t size, char* name, size_t name_size, char* singer, size_t singer_size) {
	char id[ONLINE_SONG_ID], before[200], behind[200];
	bool sings = song->singer[0] != '\0';
	snprintf(id, sizeof(id), "sc-%s", song->id);
	snprintf(name, name_size, "%s", song->title);
	snprintf(singer, singer_size, "%s", sings ? song->singer : song->channel);
	if (song->seconds < A_SONG && split(song->title, before, sizeof(before), behind, sizeof(behind)) && (!sings || SongMatch_names(before, song->singer) >= 0.5f)) {
		snprintf(name, name_size, "%s", behind);
		snprintf(singer, singer_size, "%s", before);
		sings = true;
	}
	return OnlineSong_pathWith(path, size, id, name, singer, sings, song->picture);
}

void Cloud_ask(OnlineAnswer* answer, volatile bool* stop) {
	ScPage page = {0};
	char id[ONLINE_SONG_ID];
	const char* number = answer->what == ONLINE_LIKE_THIS && OnlineSong_id(answer->words, id) ? OnlineSong_cloud(id) : NULL;
	answer->answered = number ? Sc_related(number, &page, stop) : Sc_search(answer->words, &page, stop);
	answer->items = calloc(page.count > 0 ? (size_t)page.count : 1, sizeof(*answer->items));
	for (int i = 0; i < page.count && answer->items; i++) {
		OnlineItem* to = &answer->items[answer->count];
		if (!path_of(&page.songs[i], to->path, sizeof(to->path), to->title, sizeof(to->title), to->singer, sizeof(to->singer)))
			continue;
		to->seconds = page.songs[i].seconds;
		answer->count++;
	}
	Sc_freePage(&page);
}

// ------------------------------------------------------------------ those that are known

static Known* find(const char* id) {
	char other[ONLINE_SONG_ID];
	for (int i = 0; i < KNOWN; i++)
		if (known[i].path[0] && OnlineSong_id(known[i].path, other) && strcmp(id, other) == 0)
			return &known[i];
	return NULL;
}

void Cloud_know(const char* path, int seconds) {
	char id[ONLINE_SONG_ID], name[8];
	if (!OnlineSong_id(path, id) || (OnlineSong_names(path, name, sizeof(name), NULL, 0), !name[0]))
		return;
	pthread_mutex_lock(&lock);
	Known* k = find(id);
	if (!k) {
		k = &known[next_known];
		next_known = (next_known + 1) % KNOWN;
		memset(k, 0, sizeof(*k));
		snprintf(k->path, sizeof(k->path), "%s", path);
	}
	if (seconds > 0)
		k->seconds = seconds;
	pthread_mutex_unlock(&lock);
}

bool Cloud_pathOf(const char* id, char* path, size_t size) {
	pthread_mutex_lock(&lock);
	const Known* k = find(id);
	if (k)
		snprintf(path, size, "%s", k->path);
	pthread_mutex_unlock(&lock);
	return k != NULL;
}

void Cloud_lasts(const char* id, int seconds) {
	pthread_mutex_lock(&lock);
	Known* k = find(id);
	if (k && k->seconds < 1 && seconds > 0)
		k->seconds = seconds;
	pthread_mutex_unlock(&lock);
}

int Cloud_secondsOf(const char* id) {
	pthread_mutex_lock(&lock);
	const Known* k = find(id);
	const int seconds = k ? k->seconds : 0;
	pthread_mutex_unlock(&lock);
	return seconds;
}

bool Cloud_missed(const char* id, NetFileFound why) {
	pthread_mutex_lock(&lock);
	Known* k = find(id);
	const bool worth = k && !k->nowhere;
	if (worth) {
		k->missed = true;
		k->why = why;
	}
	pthread_mutex_unlock(&lock);
	return worth;
}

// ------------------------------------------------------------------ the sound

/* How sure it is that they are one song. Its name there may be "Singer - Song" or "Song - Singer". */
static float likeness(const SongIs* wanted, const ScSong* song) {
	char before[200], behind[200];
	float most = SongMatch(wanted, &(SongIs){.artist = song->singer[0] ? song->singer : song->channel, .title = song->title, .seconds = song->seconds});
	if (split(song->title, before, sizeof(before), behind, sizeof(behind))) {
		most = fmaxf(most, SongMatch(wanted, &(SongIs){.artist = before, .title = behind, .seconds = song->seconds}));
		most = fmaxf(most, SongMatch(wanted, &(SongIs){.artist = behind, .title = before, .seconds = song->seconds}));
	}
	return most;
}

/* The same song here. A wrong one is worse than none: it has to be as long, or its names have to be nearly the same. */
static NetFileFound look_for(const Known* k, char number[ONLINE_SONG_ID], volatile bool* stop) {
	char name[260], singer[160], words[440];
	ScPage page = {0};
	float surest = 0;
	OnlineSong_forLyrics(k->path, name, sizeof(name), singer, sizeof(singer));
	if (!singer[0]) { /* of a channel: the name says who sings, or nobody does */
		char title[260];
		snprintf(title, sizeof(title), "%s", name);
		if (!split(title, singer, sizeof(singer), name, sizeof(name)))
			return NET_FILE_GONE;
	}
	snprintf(words, sizeof(words), "%s %s", singer, name);
	if (!Sc_search(words, &page, stop))
		return NET_FILE_NO_ANSWER;
	const SongIs wanted = {.artist = singer, .title = name, .seconds = k->seconds};
	number[0] = '\0';
	for (int i = 0; i < page.count; i++) {
		const float sure = likeness(&wanted, &page.songs[i]);
		const bool fine = k->seconds > 0 ? abs(page.songs[i].seconds - k->seconds) <= 3 : sure >= SURE;
		/* one that is as long may only be named with less care */
		const bool other = SongMatch_otherVersion(k->path, page.songs[i].title) || (k->seconds < 1 && SongMatch_otherVersion(page.songs[i].title, k->path));
		if (fine && !other && sure > surest) {
			surest = sure;
			snprintf(number, ONLINE_SONG_ID, "%s", page.songs[i].id);
		}
	}
	Sc_freePage(&page);
	return number[0] ? NET_FILE_FOUND : NET_FILE_GONE;
}

NetFileFound Cloud_sound(const char* name, NetFileRow* row, volatile bool* should_stop) {
	char id[ONLINE_SONG_ID];
	if (!OnlineSong_id(name, id))
		return NET_FILE_SINGLE; /* an address, or an episode's */
	const char* own = OnlineSong_cloud(id);
	if (own)
		return Sc_sound(own, row, should_stop);
	pthread_mutex_lock(&lock);
	const Known* there = find(id);
	Known now = there ? *there : (Known){0};
	pthread_mutex_unlock(&lock);
	if (!now.missed)
		return NET_FILE_SINGLE;
	NetFileFound found = now.number[0] ? NET_FILE_FOUND : look_for(&now, now.number, should_stop);
	if (found == NET_FILE_FOUND)
		found = Sc_sound(now.number, row, should_stop);
	if (*should_stop)
		return NET_FILE_NO_ANSWER;
	pthread_mutex_lock(&lock);
	Known* k = find(id);
	if (k) {
		snprintf(k->number, sizeof(k->number), "%s", found == NET_FILE_FOUND ? now.number : "");
		k->nowhere = found == NET_FILE_GONE;
		k->missed = found == NET_FILE_FOUND; /* else YouTube is asked first again: maybe it was only the network */
	}
	pthread_mutex_unlock(&lock);
	if (found == NET_FILE_FOUND)
		Log_info("%s: YouTube does not give it, SoundCloud's %s is played\n", id, now.number);
	return found == NET_FILE_GONE ? now.why : found;
}
