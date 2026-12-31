#include "song_search.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "platform/platform.h"
#include "covers.h"
#include "folder.h"
#include "player.h"
#include "ui_utils.h"
#include "nxnet/job.h"
#include "nxui/app/ui_cover_panel.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_media_rows.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_tokens.h"
#include "nxui/app/ui_typing.h"

/*
 * Every song on the card, by name. A thread goes through the folders each time the page opens; what
 * it found the last time is good until it has come back. Only names are read, no file is opened.
 */
#define DEEPEST 12

typedef struct {
	char *path, *line, *plain; /* line: "Name - folder, folder"; plain: without its accents */
	int name;				   /* how much of the line is the name */
	int worth;				   /* for the words of the last time, see there */
} Song;

typedef struct {
	char root[256];
	Song* songs;
	int count, room;
} Songs;

static Songs* all; /* as of the last time */
static Job* looking;
static bool fresh; /* there are others than the page has seen */

/* ------------------------------------------------------------- finding them */

static void drop_songs(void* data) {
	Songs* songs = data;
	for (int i = 0; i < songs->count; i++) {
		free(songs->songs[i].path);
		free(songs->songs[i].line);
		free(songs->songs[i].plain);
	}
	free(songs->songs);
	free(songs);
}

static void add_song(Songs* songs, const char* path) {
	char line[600], plain[600], name[256];
	const char* folder = path + strlen(songs->root) + 1;
	name_of_file(path, name, sizeof(name));
	const int length = snprintf(line, sizeof(line), "%s", name);
	const char* between = UIKit_META_SEP;
	size_t at = (size_t)length;
	for (const char* end; (end = strchr(folder, '/')) && at < sizeof(line); folder = end + 1, between = ", ")
		if (end - folder < 4 || strncasecmp(end - 4, ".cue", 4) != 0) /* the sheet of an album in one file says nothing to anybody */
			at += (size_t)snprintf(line + at, sizeof(line) - at, "%s%.*s", between, (int)(end - folder), folder);
	UITyping_fold(line, plain, sizeof(plain));
	if (songs->count == songs->room) {
		const int room = songs->room ? songs->room * 2 : 256;
		Song* list = realloc(songs->songs, (size_t)room * sizeof(*list));
		if (!list)
			return;
		songs->songs = list;
		songs->room = room;
	}
	const Song song = {strdup(path), strdup(line), strdup(plain), length, -1};
	songs->songs[songs->count++] = song;
	if (!song.path || !song.line || !song.plain) {
		songs->count--;
		free(song.path);
		free(song.line);
		free(song.plain);
	}
}

static void walk(Songs* songs, const char* path, int depth, volatile bool* stop) {
	Folder folder;
	if (!Folder_read(&folder, path, false))
		return;
	for (int i = 0; i < folder.count && !__atomic_load_n(stop, __ATOMIC_ACQUIRE); i++) {
		char below[768];
		if (snprintf(below, sizeof(below), "%s/%s", path, folder.entries[i].name) >= (int)sizeof(below))
			continue;
		if (!folder.entries[i].is_folder)
			add_song(songs, below);
		else if (depth < DEEPEST)
			walk(songs, below, depth + 1, stop);
	}
	Folder_free(&folder);
}

static int by_line(const void* a, const void* b) {
	return strcmp(((const Song*)a)->plain, ((const Song*)b)->plain);
}

static void find_all(void* data, volatile bool* stop) {
	Songs* songs = data;
	walk(songs, songs->root, 0, stop);
	if (songs->count)
		qsort(songs->songs, (size_t)songs->count, sizeof(Song), by_line);
}

static void begin(const char* root) {
	Songs* songs = calloc(1, sizeof(*songs));
	if (!songs)
		return;
	snprintf(songs->root, sizeof(songs->root), "%s", root);
	Job_leave(&looking);
	looking = Job_start(find_all, songs, drop_songs);
}

/* True: they have come. */
static bool take_all(void) {
	if (!Job_done(looking))
		return false;
	if (all)
		drop_songs(all);
	all = Job_take(&looking);
	fresh = true;
	return true;
}

/* ------------------------------------------------------------- which of them */

#define WORTH_MOST (UI_TYPING_FAREST * 2 + 1)

/* 0 is best, -1: not at all. A name that goes with the words is better than one that a folder has to help. */
static int worth(const Song* song, const char* wanted, bool nearly) {
	char name[600];
	/* the separator has no accents, so it is where the name ends in both */
	const char* end = strstr(song->plain, UIKit_META_SEP);
	snprintf(name, sizeof(name), "%.*s", end ? (int)(end - song->plain) : (int)strlen(song->plain), song->plain);
	const int far = UITyping_far(name, wanted, nearly), whole = far < 0 && end ? UITyping_far(song->plain, wanted, nearly) : -1;
	return far >= 0 ? far : whole >= 0 ? UI_TYPING_FAREST + whole
									   : -1;
}

/* The best first; how many there are, whatever fits into the list. Where nothing goes with the words, what nearly does. */
static int find(const char* words, int* list, int most) {
	char wanted[UI_TYPING_MOST * 2];
	int count = 0, best = WORTH_MOST;
	UITyping_fold(words, wanted, sizeof(wanted));
	for (int nearly = 0; nearly < 2 && all && best == WORTH_MOST; nearly++)
		for (int i = 0; i < all->count; i++) {
			const int now = all->songs[i].worth = worth(&all->songs[i], wanted, nearly);
			best = now >= 0 && now < best ? now : best;
		}
	for (int round = best; round < WORTH_MOST && all; round++)
		for (int i = 0; i < all->count; i++)
			if (all->songs[i].worth == round) {
				if (count < most)
					list[count] = i;
				count++;
			}
	return count;
}

static int offer_songs(const char* words, const char** lines, const char** paths, int most) {
	int list[UI_TYPING_OFFERS];
	const int count = find(words, list, most < UI_TYPING_OFFERS ? most : UI_TYPING_OFFERS);
	for (int i = 0; i < count && i < most; i++) {
		lines[i] = all->songs[list[i]].line;
		paths[i] = all->songs[list[i]].path;
	}
	return count < most ? count : most;
}

static bool others(void) {
	(void)take_all();
	const bool now = fresh;
	fresh = false;
	return now;
}

/* A line that was offered, now or some other day, is that song. Of a long one only the beginning is
 * left, which others may have too, and a name without a folder may just as well have been typed. */
static const Song* song_of(const char* words) {
	const size_t length = strlen(words);
	const Song* found = NULL;
	for (int i = 0; all && i < all->count; i++) {
		const Song* song = &all->songs[i];
		if (strncmp(song->line, words, length) != 0 || (song->line[length] && length < UI_TYPING_MOST - 4))
			continue;
		if (found && strcmp(found->line, song->line) != 0)
			return NULL;
		found = found ? found : song;
	}
	return found && (found->line[found->name] || find(words, NULL, 0) == 1) ? found : NULL;
}

/* ------------------------------------------------------------- for the pages */

void SongSearch_begin(const char* root) {
	begin(root);
}

bool SongSearch_changed(void) {
	return others();
}

bool SongSearch_isLooking(void) {
	return looking != NULL;
}

int SongSearch_offer(const char* words, const char** lines, const char** paths, int most) {
	return offer_songs(words, lines, paths, most);
}

const char* SongSearch_chosen(const char* words) {
	const Song* song = song_of(words);
	return song ? song->path : NULL;
}

int SongSearch_find(const char* words, int** list) {
	int* fits = all && all->count ? realloc(*list, (size_t)all->count * sizeof(**list)) : NULL;
	if (!fits)
		return 0;
	*list = fits;
	return find(words, fits, all->count);
}

bool SongSearch_fitsWell(int song, const char* words) {
	return strchr(words + strspn(words, " "), ' ') || all->songs[song].worth % UI_TYPING_FAREST < UI_TYPING_INSIDE;
}

const char* SongSearch_path(int song) {
	return all->songs[song].path;
}

void SongSearch_row(int index, UIMediaRow* row) {
	static char name[256];
	const Song* song = &all->songs[index];
	const CoverInfo* cover = Covers_look(song->path, UIApp_mediaPictureSide(), UI_RADIUS_THUMB);
	snprintf(name, sizeof(name), "%.*s", song->name, song->line);
	row->title = name;
	row->text = song->line[song->name] ? song->line + song->name + strlen(UIKit_META_SEP) : "";
	row->pictures = true;
	row->picture = !cover ? NULL : cover->image ? cover->image
												: folder_cover(song->path, UIApp_mediaPictureSide());
}
