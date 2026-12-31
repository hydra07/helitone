#include "online.h"
#include "cloud.h"
#include "goes_with.h"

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
#include "nxapi/soundcloud.h"
#include "nxapi/youtube_choices.h"

#define FOLDER APP_DATA
#define RECENT_FILE FOLDER "/online.txt" /* a line each: seconds, a space, the path */
#define VISITOR_FILE FOLDER "/visitor.txt"
#define RECENT_MOST 60
#define REFUSED_MOST 2 /* addresses that are new and of no use */
/* For the songs on their way. On a device with 1 GB some 90 MB, which is an hour and a half of music; the least does for
 * this one, the next and the last. */
#define MEMORY_LEAST (40u << 20)
#define MEMORY_MOST (96u << 20)
#define MEMORY_PART 6 /* and no more than a sixth of what is free */

static OnlineItem recent[RECENT_MOST];
static int recent_count;
static bool recent_read, recent_changed;

// ------------------------------------------------------------------ where the sound is

/* SoundCloud is asked for one that YouTube does not give, and for one whose addresses it refuses itself. In the middle of a song it is too late for
 * that: this one ends, and whoever plays it again hears it from there. */
static NetFileFound find_sound(const char* path, char* url, size_t size, volatile bool* should_stop) {
	char id[ONLINE_SONG_ID];
	NetFileState state;
	if (!OnlineSong_id(path, id))
		return NET_FILE_GONE;
	const bool begun = NetFile_look(path, &state) && state.size >= 0;
	if (state.refused >= REFUSED_MOST && Cloud_missed(id, NET_FILE_NO_ANSWER))
		return begun ? NET_FILE_GONE : NET_FILE_NO_ANSWER;
	YtFilm* film = Yt_film(id, should_stop);
	const YtStream* sound = film ? Yt_sound(film) : NULL;
	const bool fits = sound && strlen(sound->url) < size;
	const NetFileFound found = fits ? NET_FILE_FOUND : film ? NET_FILE_GONE
															: NET_FILE_NO_ANSWER;
	if (fits)
		strcpy(url, sound->url);
	if (film)
		Cloud_lasts(id, (int)((film->length_ms + 500) / 1000));
	Yt_freeFilm(film);
	if (!fits && !*should_stop && !(begun && found == NET_FILE_NO_ANSWER) && Cloud_missed(id, found) && !begun)
		return NET_FILE_NO_ANSWER; /* it is asked for once more, and then it is looked for over there */
	return found;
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
	Cloud_know(path, 0);
	if (OnlineSong_id(path, id) && Downloader_fileOf(id, file, sizeof(file))) {
		FILE* there = fopen(file, "rb");
		if (there)
			return there;
	}
	return OnlineSong_id(path, id) && name_of(id, file, sizeof(file)) ? NetFile_open(file) : NULL;
}

static size_t memory = MEMORY_LEAST;

static size_t memory_for_songs(void) {
	char line[128];
	unsigned long long free_kb = 0;
	FILE* file = fopen("/proc/meminfo", "r");
	while (file && !free_kb && fgets(line, sizeof(line), file))
		(void)sscanf(line, "MemAvailable: %llu", &free_kb);
	if (file)
		fclose(file);
	const unsigned long long part = free_kb * 1024 / MEMORY_PART;
	return part < MEMORY_LEAST ? MEMORY_LEAST : part > MEMORY_MOST ? MEMORY_MOST
																   : (size_t)part;
}

size_t Online_memory(void) {
	return memory;
}

void Online_init(void) {
	Yt_setVisitorFile(VISITOR_FILE);
	Cloud_init();
	memory = memory_for_songs();
	NetFile_init(find_sound, Player_givesUpWaiting, memory);
	NetFile_setRows(Cloud_sound);
	SongFile_setOpener(open_song);
}

void Online_quit(void) {
	Online_keepRecent();
	GoesWith_quit();
	NetFile_forget();
}

// ------------------------------------------------------------------ asking

static void ask(void* data, volatile bool* stop) {
	OnlineAnswer* answer = data;
	YtPage page = {0};
	char id[ONLINE_SONG_ID];
	int from_name = 0;
	if (answer->what == ONLINE_CLOUD || (answer->what == ONLINE_LIKE_THIS && OnlineSong_id(answer->words, id) && OnlineSong_cloud(id))) {
		Cloud_ask(answer, stop);
		return;
	}
	switch (answer->what) {
	case ONLINE_CLOUD:
		break;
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

static OnlineAnswer* question(OnlineWhat what, const char* words) {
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
	return answer;
}

Job* Online_ask(OnlineWhat what, const char* words) {
	OnlineAnswer* answer = question(what, words);
	return answer ? Job_start(ask, answer, Online_drop) : NULL;
}

OnlineAnswer* Online_answer(OnlineWhat what, const char* words, volatile bool* stop) {
	OnlineAnswer* answer = question(what, words);
	if (answer)
		ask(answer, stop);
	return answer;
}

static void picture_of(const char* path, bool large, char* file, size_t file_size, char* url, size_t url_size) {
	char id[ONLINE_SONG_ID] = "", name[72];
	(void)OnlineSong_id(path, id);
	snprintf(file, file_size, APP_TMP "/%s%s.jpg", id, large ? "-cover" : "");
	OnlineSong_picture(path, name, sizeof(name));
	url[0] = '\0';
	if (!OnlineSong_cloud(id))
		Yt_picture(id, large, url, url_size);
	else if (name[0])
		Sc_picture(name, large, url, url_size);
}

void Online_picture(const char* path, char* file, size_t file_size, char* url, size_t url_size) {
	picture_of(path, false, file, file_size, url, url_size);
}

void Online_cover(const char* path, char* file, size_t file_size, char* url, size_t url_size) {
	picture_of(path, true, file, file_size, url, url_size);
}

void Online_pictureOf(const char* id, char* file, size_t file_size, char* url, size_t url_size) {
	char path[512];
	if (Cloud_pathOf(id, path, sizeof(path)) || OnlineSong_path(path, sizeof(path), id, "", "", true))
		Online_picture(path, file, file_size, url, url_size);
	else
		file[0] = url[0] = '\0';
}

// ------------------------------------------------------------------ what comes next

OnlineReady Online_prepare(const char* path) {
	char id[ONLINE_SONG_ID], name[64];
	NetFileState state;
	if (!OnlineSong_id(path, id) || !name_of(id, name, sizeof(name)))
		return ONLINE_GONE;
	Cloud_know(path, 0);
	if (Downloader_fileOf(id, NULL, 0))
		return ONLINE_READY;
	if (NetFile_look(name, &state) && (state.ready || state.gone))
		return state.ready ? ONLINE_READY : ONLINE_GONE;
	if (state.failed)
		return ONLINE_SILENT;
	NetFile_prepare(name);
	return ONLINE_COMING;
}

OnlineReady Online_again(const char* path) {
	char id[ONLINE_SONG_ID], name[64];
	const OnlineReady is = Online_prepare(path);
	if (is == ONLINE_SILENT && OnlineSong_id(path, id) && name_of(id, name, sizeof(name)))
		NetFile_prepare(name); /* the one that failed goes, and it begins anew */
	return is;
}

bool Online_breaksOff(const char* path) {
	char id[ONLINE_SONG_ID], name[64];
	NetFileState state;
	if (!OnlineSong_id(path, id) || !name_of(id, name, sizeof(name)) || !NetFile_look(name, &state) || !state.failed || state.size < 0)
		return false;
	NetFile_prepare(name);
	return true;
}

int64_t Online_sizeOfId(const char* id) {
	char name[64];
	NetFileState state;
	return name_of(id, name, sizeof(name)) && NetFile_look(name, &state) && state.size > 0 ? state.size : 0;
}

int64_t Online_sizeOf(const char* path) {
	char id[ONLINE_SONG_ID];
	return OnlineSong_id(path, id) ? Online_sizeOfId(id) : 0;
}

bool Online_pathOf(const char* id, char* path, size_t size) {
	return Cloud_pathOf(id, path, size);
}

static bool is_in_memory(const char* id, char* name, size_t size) {
	NetFileState state;
	return name_of(id, name, size) && NetFile_look(name, &state) && state.whole;
}

bool Online_isWhole(const char* path) {
	char id[ONLINE_SONG_ID], name[64];
	return OnlineSong_id(path, id) && (Downloader_fileOf(id, NULL, 0) || is_in_memory(id, name, sizeof(name)));
}

FILE* Online_openWhole(const char* id) {
	char name[64];
	return is_in_memory(id, name, sizeof(name)) ? NetFile_open(name) : NULL;
}

FILE* Online_openToKeep(const char* id, volatile bool* should_stop) {
	char name[64];
	const bool there = OnlineSong_cloud(id) || Cloud_missed(id, NET_FILE_GONE);
	return there && name_of(id, name, sizeof(name)) ? NetFile_openToKeep(name, should_stop) : NULL;
}

void Online_track(const OnlineItem* item, QueueSong* track) {
	Cloud_know(item->path, item->seconds);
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
	char id[ONLINE_SONG_ID];
	read_recent();
	/* one that was offered while somebody typed comes without its length: known since it was played */
	for (int i = 0; i < recent_count; i++)
		if (recent[i].seconds < 1 && OnlineSong_id(recent[i].path, id) && (recent[i].seconds = Cloud_secondsOf(id)) > 0)
			recent_changed = true;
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
	GoesWith_forget();
	read_recent();
	recent_changed = recent_changed || recent_count;
	recent_count = 0;
}

void Online_keepRecent(void) {
	GoesWith_keep();
	if (!recent_changed)
		return;
	mkdir(FOLDER, 0755);
	FILE* file = File_begin(RECENT_FILE);
	if (!file)
		return;
	for (int i = 0; i < recent_count; i++)
		fprintf(file, "%d %s\n", recent[i].seconds, recent[i].path);
	if (File_end(file, RECENT_FILE, false))
		recent_changed = false;
}
