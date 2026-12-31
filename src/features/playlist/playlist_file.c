#include "playlist_file.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "platform/platform.h"
#include "folder.h"
#include "online_song.h"
#include "player.h"
#include "nxav/cue_sheet.h"
#include "nxav/old_text.h"

#define ENDING ".m3u"
#define LARGEST (4 << 20)
#define TITLE "#EXTINF:"

/* ------------------------------------------------------------- the file as a text */

/* To be freed; NULL: it cannot be read */
static char* read_all(const char* path) {
	FILE* file = fopen(path, "rb");
	if (!file)
		return NULL;
	size_t have = 0, room = 0;
	char* text = NULL;
	for (size_t got = 1; got && have < LARGEST;) {
		if (have + 4096 > room) {
			char* more = realloc(text, room = room ? room * 2 : 8192);
			if (!more) {
				free(text);
				text = NULL;
				break;
			}
			text = more;
		}
		got = fread(text + have, 1, room - have - 1, file);
		have += got;
		text[have] = '\0';
	}
	fclose(file);
	return OldText_whole(text, have);
}

/* Goes from song to song in it. A song is a line with where it is; before that there may be one with what it is called. */
typedef struct {
	const char* rest;
	const char *begin, *end; /* all that belongs to this one, up to the next */
	char path[512], name[256];
} Songs;

static bool next_song(Songs* s) {
	s->name[0] = '\0';
	s->begin = s->rest;
	while (*s->rest) {
		const char* line = s->rest;
		const size_t whole = strcspn(line, "\n");
		size_t length = whole;
		while (length && line[length - 1] == '\r')
			length--;
		s->rest = line + whole + (line[whole] == '\n');
		if (length && line[0] != '#') {
			snprintf(s->path, sizeof(s->path), "%.*s", (int)length, line);
			s->end = s->rest;
			return true;
		}
		const char* comma = length > strlen(TITLE) && strncmp(line, TITLE, strlen(TITLE)) == 0 ? memchr(line, ',', length) : NULL;
		if (comma)
			snprintf(s->name, sizeof(s->name), "%.*s", (int)(line + length - comma - 1), comma + 1);
		else if (length)
			s->begin = s->rest; /* the head of the file, or a remark: it stays when this song goes */
	}
	return false;
}

static bool can_play(const char* path) {
	char room[1024];
	return OnlineSong_is(path) || access(CueSheet_onCard(path, room, sizeof(room)), F_OK) == 0;
}

/* ------------------------------------------------------------- all of them */

static bool path_of(const char* name, char* path, size_t size) {
	return snprintf(path, size, PLAYLIST_FOLDER "/%s" ENDING, name) < (int)size;
}

static int by_name(const void* a, const void* b) {
	return strcasecmp(((const Playlist*)a)->name, ((const Playlist*)b)->name);
}

int Playlist_list(Playlist* lists, int most) {
	int count = 0;
	Folder_make(PLAYLIST_FOLDER);
	DIR* all = opendir(PLAYLIST_FOLDER);
	for (struct dirent* e; all && count < most && (e = readdir(all));) {
		const int length = (int)strlen(e->d_name) - (int)strlen(ENDING);
		if (e->d_name[0] == '.' || length < 1 || strcasecmp(e->d_name + length, ENDING) != 0)
			continue;
		Playlist* list = &lists[count++];
		snprintf(list->name, sizeof(list->name), "%.*s", length, e->d_name);
		snprintf(list->path, sizeof(list->path), PLAYLIST_FOLDER "/%s", e->d_name);
		list->songs = 0;
		char* text = read_all(list->path);
		for (Songs s = {.rest = text ? text : ""}; next_song(&s);)
			list->songs++;
		free(text);
	}
	if (all)
		closedir(all);
	qsort(lists, (size_t)count, sizeof(lists[0]), by_name);
	return count;
}

bool Playlist_isName(const char* name) {
	return name[0] && name[0] != '.' && !strchr(name, '/');
}

bool Playlist_make(const char* name, char* path, size_t size) {
	Folder_make(PLAYLIST_FOLDER);
	FILE* file = Playlist_isName(name) && path_of(name, path, size) ? fopen(path, "wx") : NULL; /* only if there is none */
	if (!file)
		return false;
	fputs("#EXTM3U\n", file);
	return fclose(file) == 0;
}

bool Playlist_rename(const char* path, const char* name) {
	char other[512];
	return Playlist_isName(name) && path_of(name, other, sizeof(other)) &&
		   (strcmp(other, path) == 0 || (access(other, F_OK) != 0 && rename(path, other) == 0));
}

bool Playlist_delete(const char* path) {
	return unlink(path) == 0;
}

/* ------------------------------------------------------------- what is in one */

int Playlist_read(const char* path, QueueSong* songs, int most) {
	int count = 0;
	char* text = read_all(path);
	for (Songs s = {.rest = text ? text : ""}; count < most && next_song(&s);) {
		if (!can_play(s.path))
			continue;
		QueueSong* song = &songs[count++];
		snprintf(song->path, sizeof(song->path), "%s", s.path);
		snprintf(song->name, sizeof(song->name), "%s", s.name[0] ? s.name : Folder_nameOf(s.path));
		song->format = OnlineSong_is(s.path) ? AUDIO_FORMAT_M4A : Player_detectFormat(s.path);
	}
	free(text);
	return count;
}

static bool is_among(const QueueSong* songs, int count, const char* path) {
	while (count > 0)
		if (strcmp(songs[--count].path, path) == 0)
			return true;
	return false;
}

int Playlist_add(const char* path, const QueueSong* songs, int count) {
	int added = 0;
	bool* known = calloc((size_t)count + 1, sizeof(*known));
	char* text = read_all(path);
	for (Songs s = {.rest = text ? text : ""}; known && next_song(&s);)
		for (int i = 0; i < count; i++)
			known[i] |= strcmp(songs[i].path, s.path) == 0;
	const size_t length = text ? strlen(text) : 0;
	FILE* file = known ? fopen(path, "ab") : NULL;
	if (file && length && text[length - 1] != '\n') /* another program has written it */
		fputc('\n', file);
	for (int i = 0; file && i < count; i++)
		if (!known[i] && songs[i].path[0] && !is_among(songs, i, songs[i].path))
			added += fprintf(file, TITLE "0,%s\n%s\n", songs[i].name[0] ? songs[i].name : songs[i].path, songs[i].path) > 0;
	if (!file || fclose(file) != 0)
		added = -1;
	free(text);
	free(known);
	return added;
}

bool Playlist_set(const char* path, const QueueSong* songs, int count) {
	char *made = NULL, *before = read_all(path);
	size_t size = 0;
	FILE* text = open_memstream(&made, &size);
	if (text)
		fputs("#EXTM3U\n", text);
	for (int i = 0; text && i < count; i++)
		fprintf(text, TITLE "0,%s\n%s\n", songs[i].name[0] ? songs[i].name : songs[i].path, songs[i].path);
	bool fine = text && fclose(text) == 0 && made;
	fine = fine && ((before && strcmp(before, made) == 0) || File_write(path, made));
	free(made);
	free(before);
	return fine;
}

bool Playlist_remove(const char* path, int index) {
	bool done = false;
	char* text = read_all(path);
	for (Songs s = {.rest = text ? text : ""}; !done && next_song(&s);) {
		if (!can_play(s.path) || index-- > 0)
			continue;
		FILE* file = File_begin(path);
		if (file) {
			(void)fwrite(text, 1, (size_t)(s.begin - text), file);
			(void)fputs(s.end, file);
		}
		done = File_end(file, path, true);
		break;
	}
	free(text);
	return done;
}
