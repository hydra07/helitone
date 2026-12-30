#include "online.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "platform/platform.h"
#include "downloader.h"
#include "online_song.h"
#include "player.h"
#include "nxui/app/ui_language.h"
#include "nxav/song_file.h"
#include "nxnet/net_file.h"
#include "nxapi/youtube_choices.h"

#define FOLDER APP_DATA
#define RECENT_FILE FOLDER "/online.txt" /* a line each: seconds, a space, the path */
#define VISITOR_FILE FOLDER "/visitor.txt"
#define RECENT_MOST 60
#define MEMORY (40 << 20) /* for the songs on their way: this one, the next and the last */

static OnlineItem recent[RECENT_MOST];
static int recent_count;
static bool recent_read, recent_changed;

// ------------------------------------------------------------------ where the sound is

static NetFileFound find_sound(const char* path, char* url, size_t size, volatile bool* should_stop) {
	char id[ONLINE_SONG_ID];
	if (!OnlineSong_id(path, id))
		return NET_FILE_GONE;
	YtFilm* film = Yt_film(id, should_stop);
	if (!film)
		return NET_FILE_NO_ANSWER;
	const YtStream* sound = Yt_sound(film);
	const bool fits = sound && strlen(sound->url) < size;
	if (fits)
		strcpy(url, sound->url);
	Yt_freeFilm(film);
	return fits ? NET_FILE_FOUND : NET_FILE_GONE;
}

/* What a song is called in memory: one of a search and one of a list of what was played may be named differently. */
static bool name_of(const char* id, char* name, size_t size) {
	return OnlineSong_path(name, size, id, "", "", true);
}

/* One that is kept on the card is played from there, wherever it was chosen. An episode of a podcast
 * has an address of its own. */
static FILE* open_song(const char* path) {
	char id[ONLINE_SONG_ID], file[768];
	if (strncmp(path, "http://", 7) == 0 || strncmp(path, "https://", 8) == 0)
		return NetFile_open(path);
	if (!OnlineSong_is(path))
		return NULL;
	if (OnlineSong_id(path, id) && Downloader_fileOf(id, file, sizeof(file))) {
		FILE* there = fopen(file, "rb");
		if (there)
			return there;
	}
	return OnlineSong_id(path, id) && name_of(id, file, sizeof(file)) ? NetFile_open(file) : NULL;
}

void Online_init(void) {
	Yt_setVisitorFile(VISITOR_FILE);
	NetFile_init(find_sound, Player_givesUpWaiting, MEMORY);
	SongFile_setOpener(open_song);
}

static Job* asked; /* what goes with a song (Online_more) */

void Online_quit(void) {
	Online_keepRecent();
	Job_leave(&asked);
	NetFile_forget();
}

// ------------------------------------------------------------------ asking

static void ask(void* data, volatile bool* stop) {
	OnlineAnswer* answer = data;
	YtPage page = {0};
	char id[ONLINE_SONG_ID];
	int from_name = 0;
	switch (answer->what) {
	case ONLINE_SONGS:
		answer->answered = Yt_songs(answer->words, &page, stop);
		break;
	case ONLINE_OTHERS:
		answer->answered = Yt_search(answer->words, YT_ONLY_VIDEOS, &page, stop);
		break;
	case ONLINE_LIKE_THIS:
		if (OnlineSong_id(answer->words, id)) {
			answer->answered = Yt_mix(id, &page, stop);
		} else if ((answer->answered = Yt_songs(answer->words, &page, stop)) && page.count) {
			char first[sizeof(page.items[0].id)];
			memcpy(first, page.items[0].id, sizeof(first));
			answer->answered = Yt_mix(first, &page, stop);
			from_name = 1; /* it begins with that song, which is on the card */
		}
		break;
	}
	answer->items = calloc(page.count > 0 ? (size_t)page.count : 1, sizeof(*answer->items));
	for (int i = from_name; i < page.count && answer->items; i++) {
		const YtItem* from = &page.items[i];
		OnlineItem* to = &answer->items[answer->count];
		if (from->kind != YT_VIDEO || from->live || from->upcoming || /* on air: there is no end of it to fetch */
			!OnlineSong_path(to->path, sizeof(to->path), from->id, from->title, from->channel,
							 answer->what != ONLINE_OTHERS))
			continue;
		snprintf(to->title, sizeof(to->title), "%s", from->title);
		snprintf(to->singer, sizeof(to->singer), "%s", from->channel);
		to->seconds = from->seconds;
		answer->count++;
	}
	Yt_freePage(&page);
}

void Online_drop(void* data) {
	OnlineAnswer* answer = data;
	if (!answer)
		return;
	free(answer->items);
	free(answer);
}

/* Whose texts, and whose songs come first */
static void speak(void) {
	char country[8] = "";
	if (!Country_code(country, sizeof(country)))
		snprintf(country, sizeof(country), "US");
	Yt_setLanguage(UILanguage_chosen()[0] ? UILanguage_chosen() : UILanguage_ofCountry(country), country);
}

Job* Online_ask(OnlineWhat what, const char* words) {
	OnlineAnswer* answer = calloc(1, sizeof(*answer));
	if (!answer)
		return NULL;
	speak();
	answer->what = what;
	if (snprintf(answer->words, sizeof(answer->words), "%s", words) >= (int)sizeof(answer->words) && what == ONLINE_LIKE_THIS) {
		/* only its end is of use, which has the id */
		char id[ONLINE_SONG_ID];
		if (OnlineSong_id(words, id))
			(void)OnlineSong_path(answer->words, sizeof(answer->words), id, "", "", false);
	}
	return Job_start(ask, answer, Online_drop);
}

void Online_picture(const char* id, char* file, size_t file_size, char* url, size_t url_size) {
	snprintf(file, file_size, APP_TMP "/%s.jpg", id);
	Yt_picture(id, false, url, url_size);
}

// ------------------------------------------------------------------ what comes next

#define AGAIN_S 20 /* after a question nobody answered */

int Online_more(const char* song, QueueSong* tracks, int most) {
	static char about[512];
	static time_t not_before;
	int count = 0;
	if (asked && strcmp(about, song) != 0)
		Job_leave(&asked);
	if (!asked) {
		if (strcmp(about, song) == 0 && time(NULL) < not_before)
			return 0;
		snprintf(about, sizeof(about), "%s", song);
		not_before = time(NULL) + AGAIN_S;
		asked = Online_ask(ONLINE_LIKE_THIS, song);
		return 0;
	}
	if (!Job_done(asked))
		return 0;
	OnlineAnswer* answer = Job_take(&asked);
	const bool answered = answer->answered;
	for (int i = 0; i < answer->count && count < most; i++)
		Online_track(&answer->items[i], &tracks[count++]);
	Online_drop(answer);
	if (count)
		about[0] = '\0';
	return count || !answered ? count : -1;
}

OnlineReady Online_prepare(const char* path) {
	char id[ONLINE_SONG_ID], name[64];
	NetFileState state;
	if (!OnlineSong_id(path, id) || !name_of(id, name, sizeof(name)))
		return ONLINE_GONE;
	if (Downloader_fileOf(id, NULL, 0))
		return ONLINE_READY;
	if (NetFile_look(name, &state) && (state.ready || state.gone))
		return state.ready ? ONLINE_READY : ONLINE_GONE;
	if (!state.failed) /* there is no net: when it is its turn it is tried again */
		NetFile_prepare(name);
	return ONLINE_COMING;
}

static bool is_in_memory(const char* id, char* name, size_t size) {
	NetFileState state;
	return name_of(id, name, size) && NetFile_look(name, &state) && state.size > 0 && state.here >= state.size;
}

bool Online_isWhole(const char* path) {
	char id[ONLINE_SONG_ID], name[64];
	return OnlineSong_id(path, id) && (Downloader_fileOf(id, NULL, 0) || is_in_memory(id, name, sizeof(name)));
}

FILE* Online_openWhole(const char* id) {
	char name[64];
	return is_in_memory(id, name, sizeof(name)) ? NetFile_open(name) : NULL;
}

void Online_track(const OnlineItem* item, QueueSong* track) {
	memset(track, 0, sizeof(*track));
	snprintf(track->path, sizeof(track->path), "%s", item->path);
	snprintf(track->name, sizeof(track->name), "%s", item->title);
	track->format = AUDIO_FORMAT_M4A;
}

// ------------------------------------------------------------------ what was played

static void read_recent(void) {
	char line[600];
	if (recent_read)
		return;
	recent_read = true;
	FILE* file = fopen(RECENT_FILE, "r");
	while (file && recent_count < RECENT_MOST && fgets(line, sizeof(line), file)) {
		OnlineItem* item = &recent[recent_count];
		char* path = strchr(line, ' ');
		char id[ONLINE_SONG_ID];
		line[strcspn(line, "\r\n")] = '\0';
		if (!path || !OnlineSong_id(++path, id) || strlen(path) >= sizeof(item->path))
			continue;
		memset(item, 0, sizeof(*item));
		strcpy(item->path, path);
		item->seconds = atoi(line);
		OnlineSong_names(path, item->title, sizeof(item->title), item->singer, sizeof(item->singer));
		recent_count++;
	}
	if (file)
		fclose(file);
}

int Online_recent(const OnlineItem** items) {
	read_recent();
	*items = recent;
	return recent_count;
}

void Online_played(const OnlineItem* item) {
	char id[ONLINE_SONG_ID], other[ONLINE_SONG_ID];
	const OnlineItem now = *item; /* it may be one of them */
	read_recent();
	if (!OnlineSong_id(now.path, id))
		return;
	int at = 0;
	while (at < recent_count && !(OnlineSong_id(recent[at].path, other) && strcmp(id, other) == 0))
		at++;
	if (at == 0 && recent_count)
		return;
	if (at == recent_count && recent_count < RECENT_MOST)
		recent_count++;
	if (at == RECENT_MOST)
		at--;
	memmove(&recent[1], &recent[0], sizeof(recent[0]) * (size_t)at);
	recent[0] = now;
	recent_changed = true;
}

void Online_forgetRecent(void) {
	read_recent();
	recent_changed = recent_changed || recent_count;
	recent_count = 0;
}

void Online_keepRecent(void) {
	if (!recent_changed)
		return;
	mkdir(FOLDER, 0755);
	FILE* file = fopen(RECENT_FILE ".tmp", "w");
	if (!file)
		return;
	for (int i = 0; i < recent_count; i++)
		fprintf(file, "%d %s\n", recent[i].seconds, recent[i].path);
	const bool failed = ferror(file) != 0;
	if (fclose(file) == 0 && !failed && rename(RECENT_FILE ".tmp", RECENT_FILE) == 0)
		recent_changed = false;
}
