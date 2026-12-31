#include "platform/platform.h"
#include "music_index.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "folder.h"
#include "nxav/cue_sheet.h"
#include "nxav/media_tags.h"
#include "nxav/old_text.h"
#include "nxui/app/ui_typing.h"

#define SONGS_MOST 20000
#define DEEPEST 12
#define FILE_MOST (32 << 20)
#define HEAD "Helitone's music, 1"
#define BLOCK (64 << 10)
#define KEY 400

// ------------------------------------------------------------------ texts: all of them go at once

struct MusicBlock {
	struct MusicBlock* next;
	size_t used, room;
	char text[];
};

static char* keep_text(MusicIndex* m, const char* text, size_t length) {
	struct MusicBlock* b = m->blocks;
	if (!b || b->room - b->used <= length) {
		const size_t room = length + 1 > BLOCK ? length + 1 : BLOCK;
		b = malloc(sizeof(*b) + room);
		if (!b)
			return NULL;
		*b = (struct MusicBlock){.next = m->blocks, .room = room};
		m->blocks = b;
	}
	char* to = b->text + b->used;
	memcpy(to, text, length);
	to[length] = '\0';
	b->used += length + 1;
	return to;
}

/* A tab and a line's end mean something in the file */
static const char* keep_name(MusicIndex* m, const char* text) {
	char* to = keep_text(m, text, strlen(text));
	for (char* c = to; c && *c; c++)
		*c = (unsigned char)*c < ' ' ? ' ' : *c;
	return to ? to : "";
}

void MusicIndex_free(MusicIndex* m) {
	if (!m)
		return;
	while (m->blocks) {
		struct MusicBlock* next = m->blocks->next;
		free(m->blocks);
		m->blocks = next;
	}
	free(m->songs);
	free(m->albums);
	free(m->artists);
	free(m->genres);
	free(m->by_title);
	free(m->by_album);
	free(m->by_artist);
	free(m->by_genre);
	free(m->album_of);
	free(m->newest);
	free(m);
}

// ------------------------------------------------------------------ in order

/* What a name is put in order by. A Chinese letter counts as the first letter of how it is read, behind all Latin names that
 * begin so, and then by its place in the dictionary. */
static void key_of(const char* name, char* key, size_t size) {
	char plain[KEY];
	size_t n = 0;
	UITyping_fold(name, plain, sizeof(plain));
	const char* p = plain + strspn(plain, " \"'([.");
	p += strncmp(p, "the ", 4) == 0 && p[4] ? 4 : 0;
	while (*p && n + 5 < size) {
		const unsigned char lead = (unsigned char)*p;
		const int more = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2
										: lead >= 0xC0	 ? 1
														 : 0;
		unsigned letter = more ? lead & (0x3Fu >> more) : lead;
		int have = 1;
		for (; have <= more && (p[have] & 0xC0) == 0x80; have++)
			letter = letter << 6 | (unsigned char)(p[have] & 0x3F);
		char initial;
		const int place = more == 2 ? OldText_reading(letter, &initial) : 0;
		if (place) {
			key[n++] = initial;
			key[n++] = 0x7F;
			key[n++] = (char)(place / 200 + 1);
			key[n++] = (char)(place % 200 + 1);
		} else {
			for (int i = 0; i < have; i++)
				key[n++] = p[i];
		}
		p += have;
	}
	key[n] = '\0';
}

char MusicIndex_initial(const char* name) {
	char key[KEY];
	key_of(name, key, sizeof(key));
	return key[0] >= 'a' && key[0] <= 'z' ? key[0] : '#';
}

typedef struct {
	const char *first, *second, *third; /* one after the other decides */
	int number, index;
} Place;

static int by_place(const void* a, const void* b) {
	const Place *x = a, *y = b;
	int order = strcmp(x->first, y->first);
	order = order ? order : strcmp(x->second, y->second);
	order = order ? order : x->number - y->number;
	order = order ? order : strcmp(x->third, y->third);
	return order ? order : x->index - y->index;
}

/* What the songs are called for that; "" for all of a list means that memory has run out, and the order is any */
static const char* key_text(MusicIndex* m, const char* name) {
	char key[KEY];
	key_of(name, key, sizeof(key));
	const char* kept = keep_text(m, key, strlen(key));
	return kept ? kept : "";
}

// ------------------------------------------------------------------ whose it is

static bool is_several(const char* name) {
	static const char* const words[] = {"various artists", "various", "va", "v.a.", "v.a", "群星", "合辑", "nhiều nghệ sĩ", "nhiều ca sĩ"};
	for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++)
		if (strcasecmp(name, words[i]) == 0)
			return true;
	return false;
}

/* The first one of several: "A feat. B", "A; B", "A / B", "A、B" */
static const char* first_artist(MusicIndex* m, const char* name) {
	static const char* const between[] = {" feat. ", " feat ", " ft. ", " ft ", " featuring ", " (feat", " (ft", ";", " / ", "、", " x "};
	size_t length = strlen(name);
	for (size_t i = 0; i < sizeof(between) / sizeof(between[0]); i++) {
		const char* at = strcasestr(name, between[i]);
		if (at && at > name && (size_t)(at - name) < length)
			length = (size_t)(at - name);
	}
	while (length && name[length - 1] == ' ')
		length--;
	const char* kept = name[length] ? keep_text(m, name, length) : name;
	return kept ? kept : name;
}

/* "CD 1", "Disc2": the album is the folder above */
static bool is_disc(const char* name) {
	static const char* const words[] = {"cd", "disc", "disk", "đĩa"};
	for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
		const size_t n = strlen(words[i]);
		const char* rest = name + n;
		if (strncasecmp(name, words[i], n) != 0)
			continue;
		rest += strspn(rest, " _-.");
		if (isdigit((unsigned char)*rest) && !rest[strspn(rest, "0123456789")])
			return true;
	}
	return false;
}

/* The folder of its album */
static void home_of(const char* path, char* home, size_t size) {
	char above[512];
	Folder_above(path, home, size);
	if (is_disc(Folder_nameOf(home))) {
		Folder_above(home, above, sizeof(above));
		snprintf(home, size, "%s", above);
	}
}

// ------------------------------------------------------------------ albums, artists, genres

static bool make_albums(MusicIndex* m, const char* root, Place* places) {
	const int n = m->song_count;
	char home[512], both[KEY * 2 + 520];
	for (int i = 0; i < n; i++) {
		const MusicSong* s = &m->songs[i];
		char title[KEY];
		home_of(s->path, home, sizeof(home));
		const bool loose = !s->album[0] && strcmp(home, root) == 0;
		key_of(s->album[0] ? s->album : loose ? ""
											  : Folder_nameOf(home),
			   title, sizeof(title));
		/* one name, and one owner or one folder */
		snprintf(both, sizeof(both), "%s\x01%s", title, s->owner[0] && !is_several(s->owner) ? s->owner : home);
		const char* key = keep_text(m, both, strlen(both));
		if (!key)
			return false;
		places[i] = (Place){key, "", s->path, s->disc * 1000 + s->track, i};
	}
	qsort(places, (size_t)n, sizeof(*places), by_place);
	for (int i = 0; i < n; i++) {
		MusicSong* s = &m->songs[places[i].index];
		MusicAlbum* a = m->album_count ? &m->albums[m->album_count - 1] : NULL;
		if (!i || strcmp(places[i].first, places[i - 1].first) != 0) {
			a = &m->albums[m->album_count++];
			*a = (MusicAlbum){.first = i, .year = s->year, .artist = s->owner[0] && !is_several(s->owner) ? s->owner : is_several(s->owner) ? ""
																																			: first_artist(m, s->artist)};
			home_of(s->path, home, sizeof(home));
			a->title = s->album[0] ? s->album : strcmp(home, root) == 0 ? ""
																		: keep_name(m, Folder_nameOf(home));
		} else if (a->artist[0] && !s->owner[0] && strcasecmp(a->artist, first_artist(m, s->artist)) != 0) {
			a->artist = "";
		}
		a->count++;
		a->year = a->year ? a->year : s->year;
		a->added = s->changed > a->added ? s->changed : a->added;
		m->by_album[i] = places[i].index;
		m->album_of[places[i].index] = m->album_count - 1;
	}
	return true;
}

/* Albums are in order by their key already, which is their number */
static int make_groups(MusicIndex* m, MusicGroup* groups, int* order, Place* places, bool artists) {
	int n = 0, count = 0;
	char number[16];
	for (int k = 0; k < m->song_count; k++) {
		const int i = m->by_album[k];
		const MusicSong* s = &m->songs[i];
		const char* name = !artists ? s->genre : s->owner[0] && !is_several(s->owner) ? s->owner
																					  : first_artist(m, s->artist);
		if (!name[0])
			continue;
		snprintf(number, sizeof(number), "%08d", k); /* within one it stays as the albums are */
		const char* place = keep_text(m, number, strlen(number));
		places[n++] = (Place){key_text(m, name), place ? place : "", name, 0, i};
	}
	qsort(places, (size_t)n, sizeof(*places), by_place);
	for (int i = 0; i < n; i++) {
		if (!i || strcmp(places[i].first, places[i - 1].first) != 0)
			groups[count++] = (MusicGroup){.name = places[i].third, .first = i};
		MusicGroup* g = &groups[count - 1];
		g->albums += !g->count || m->album_of[places[i].index] != m->album_of[places[i - 1].index];
		g->count++;
		order[i] = places[i].index;
	}
	return count;
}

static int by_newest(const void* a, const void* b, void* index) {
	const MusicAlbum* all = ((const MusicIndex*)index)->albums;
	const int x = *(const int*)a, y = *(const int*)b;
	return all[x].added != all[y].added ? (all[x].added < all[y].added ? 1 : -1) : x - y;
}

static bool arrange(MusicIndex* m, const char* root) {
	const size_t n = (size_t)(m->song_count ? m->song_count : 1);
	Place* places = malloc(n * sizeof(*places));
	m->albums = malloc(n * sizeof(*m->albums));
	m->artists = malloc(n * sizeof(*m->artists));
	m->genres = malloc(n * sizeof(*m->genres));
	m->by_title = malloc(n * sizeof(int));
	m->by_album = malloc(n * sizeof(int));
	m->by_artist = malloc(n * sizeof(int));
	m->by_genre = malloc(n * sizeof(int));
	m->album_of = malloc(n * sizeof(int));
	m->newest = malloc(n * sizeof(int));
	const bool fine = places && m->albums && m->artists && m->genres && m->by_title && m->by_album && m->by_artist && m->by_genre && m->album_of && m->newest && make_albums(m, root, places);
	if (fine) {
		m->artist_count = make_groups(m, m->artists, m->by_artist, places, true);
		m->genre_count = make_groups(m, m->genres, m->by_genre, places, false);
		for (int i = 0; i < m->song_count; i++)
			places[i] = (Place){key_text(m, m->songs[i].title), key_text(m, m->songs[i].artist), m->songs[i].path, 0, i};
		qsort(places, (size_t)m->song_count, sizeof(*places), by_place);
		for (int i = 0; i < m->song_count; i++)
			m->by_title[i] = places[i].index;
		for (int i = 0; i < m->album_count; i++)
			m->newest[i] = i;
		qsort_r(m->newest, (size_t)m->album_count, sizeof(int), by_newest, m);
	}
	free(places);
	return fine;
}

// ------------------------------------------------------------------ from the card

typedef struct {
	const MusicIndex* before;
	int* places; /* a table of what `before` has, by path; -1: nothing there */
	size_t room;
	MusicIndex* made;
	int capacity;
	volatile bool* stop;
	volatile int* done;
} Search;

static size_t place_in(const Search* s, const char* path) {
	uint64_t key = 14695981039346656037ull;
	for (; *path; path++)
		key = (key ^ (unsigned char)*path) * 1099511628211ull;
	return (size_t)(key ^ key >> 32) & (s->room - 1);
}

static void make_table(Search* s) {
	if (!s->before || !s->before->song_count)
		return;
	for (s->room = 64; s->room < (size_t)s->before->song_count * 2;)
		s->room *= 2;
	s->places = malloc(s->room * sizeof(int));
	if (!s->places)
		return;
	memset(s->places, 0xFF, s->room * sizeof(int));
	for (int i = 0; i < s->before->song_count; i++) {
		size_t at = place_in(s, s->before->songs[i].path);
		while (s->places[at] >= 0)
			at = (at + 1) & (s->room - 1);
		s->places[at] = i;
	}
}

static const MusicSong* known(const Search* s, const char* path) {
	for (size_t at = s->places ? place_in(s, path) : 0; s->places && s->places[at] >= 0; at = (at + 1) & (s->room - 1))
		if (strcmp(s->before->songs[s->places[at]].path, path) == 0)
			return &s->before->songs[s->places[at]];
	return NULL;
}

static MusicSong* new_song(MusicIndex* m, int* capacity) {
	if (m->song_count == *capacity) {
		const int room = *capacity ? *capacity * 2 : 256;
		MusicSong* more = realloc(m->songs, (size_t)room * sizeof(*more));
		if (!more)
			return NULL;
		m->songs = more;
		*capacity = room;
	}
	return &m->songs[m->song_count++];
}

static bool add_song(Search* s, const char* path) {
	MusicIndex* m = s->made;
	struct stat info = {0};
	char room[1024], title[256];
	if (m->song_count >= SONGS_MOST || stat(CueSheet_onCard(path, room, sizeof(room)), &info) != 0)
		return true;
	const MusicSong* old = known(s, path);
	MusicSong* song = new_song(m, &s->capacity);
	if (!song)
		return false;
	*song = (MusicSong){.path = keep_name(m, path), .size = (int64_t)info.st_size, .changed = (int64_t)info.st_mtime};
	if (old && old->size == song->size && old->changed == song->changed) {
		song->title = keep_name(m, old->title);
		song->artist = keep_name(m, old->artist);
		song->album = keep_name(m, old->album);
		song->owner = keep_name(m, old->owner);
		song->genre = keep_name(m, old->genre);
		song->track = old->track, song->disc = old->disc, song->year = old->year;
	} else {
		MediaTags tags;
		(void)MediaTags_read(path, MEDIA_TAGS_NAMES, &tags);
		Folder_title(path, title, sizeof(title));
		song->title = keep_name(m, tags.title[0] ? tags.title : title);
		song->artist = keep_name(m, tags.artist);
		song->album = keep_name(m, tags.album);
		song->owner = keep_name(m, tags.album_artist);
		tags.genre[strcspn(tags.genre, ";/,")] = '\0'; /* the first of several */
		song->genre = keep_name(m, tags.genre);
		song->track = tags.track, song->disc = tags.disc, song->year = tags.year;
		MediaTags_free(&tags);
	}
	__atomic_add_fetch(s->done, 1, __ATOMIC_RELAXED);
	return true;
}

static bool walk(Search* s, const char* path, int depth) {
	Folder folder;
	bool fine = true;
	if (!Folder_read(&folder, path, false))
		return true;
	for (int i = 0; fine && i < folder.count; i++) {
		char below[512];
		if (__atomic_load_n(s->stop, __ATOMIC_ACQUIRE))
			fine = false;
		else if (snprintf(below, sizeof(below), "%s/%s", path, folder.entries[i].name) >= (int)sizeof(below))
			continue;
		else if (!folder.entries[i].is_folder)
			fine = add_song(s, below);
		else if (depth < DEEPEST)
			fine = walk(s, below, depth + 1);
	}
	Folder_free(&folder);
	return fine;
}

MusicIndex* MusicIndex_look(const MusicIndex* before, const char* folder, volatile bool* stop, volatile int* done) {
	Search s = {.before = before, .made = calloc(1, sizeof(MusicIndex)), .stop = stop, .done = done};
	if (!s.made)
		return NULL;
	make_table(&s);
	const bool fine = walk(&s, folder, 0) && arrange(s.made, folder);
	free(s.places);
	if (fine)
		return s.made;
	MusicIndex_free(s.made);
	return NULL;
}

// ------------------------------------------------------------------ its file

static int by_path(const void* a, const void* b, void* songs) {
	return strcmp(((const MusicSong*)songs)[*(const int*)a].path, ((const MusicSong*)songs)[*(const int*)b].path);
}

/* The order in which the card names its files may be another one the next time */
static int* paths_in_order(const MusicIndex* m) {
	int* order = malloc((size_t)(m->song_count ? m->song_count : 1) * sizeof(int));
	for (int i = 0; order && i < m->song_count; i++)
		order[i] = i;
	if (order)
		qsort_r(order, (size_t)m->song_count, sizeof(int), by_path, m->songs);
	return order;
}

bool MusicIndex_same(const MusicIndex* a, const MusicIndex* b) {
	if (!a || !b || a->song_count != b->song_count)
		return false;
	int *x = paths_in_order(a), *y = paths_in_order(b);
	bool same = x && y;
	for (int i = 0; same && i < a->song_count; i++) {
		const MusicSong *s = &a->songs[x[i]], *t = &b->songs[y[i]];
		same = s->size == t->size && s->changed == t->changed && strcmp(s->path, t->path) == 0;
	}
	free(x);
	free(y);
	return same;
}

bool MusicIndex_keep(const MusicIndex* m, const char* path) {
	FILE* file = File_begin(path);
	if (file)
		fprintf(file, "%s\n", HEAD);
	for (int i = 0; file && i < m->song_count; i++) {
		const MusicSong* s = &m->songs[i];
		fprintf(file, "%s\t%lld\t%lld\t%d\t%d\t%d\t%s\t%s\t%s\t%s\t%s\n", s->path, (long long)s->size, (long long)s->changed, s->track, s->disc, s->year, s->title, s->artist, s->album, s->owner, s->genre);
	}
	return File_end(file, path, false); /* it can be made again */
}

MusicIndex* MusicIndex_read(const char* path) {
	enum { PATH,
		   SIZE,
		   CHANGED,
		   TRACK,
		   DISC,
		   YEAR,
		   TITLE,
		   ARTIST,
		   ALBUM,
		   OWNER,
		   GENRE,
		   WORDS };
	char *text = File_read(path, FILE_MOST), *rest = text;
	const char* head = strsep(&rest, "\n");
	MusicIndex* m = head && strcmp(head, HEAD) == 0 ? calloc(1, sizeof(*m)) : NULL;
	int capacity = 0;
	while (m && rest && *rest) {
		char *line = strsep(&rest, "\n"), *words[WORDS];
		int n = 0;
		while (n < WORDS && (words[n] = strsep(&line, "\t")))
			n++;
		if (n < WORDS || words[PATH][0] != '/' || m->song_count >= SONGS_MOST)
			continue; /* cut off, or somebody has been in it */
		MusicSong* s = new_song(m, &capacity);
		if (!s)
			break;
		*s = (MusicSong){keep_name(m, words[PATH]), keep_name(m, words[TITLE]), keep_name(m, words[ARTIST]), keep_name(m, words[ALBUM]), keep_name(m, words[OWNER]), keep_name(m, words[GENRE]), atoi(words[TRACK]), atoi(words[DISC]), atoi(words[YEAR]), atoll(words[SIZE]), atoll(words[CHANGED])};
	}
	free(text);
	if (m && !arrange(m, CARD_PATH "/Music")) {
		MusicIndex_free(m);
		m = NULL;
	}
	return m;
}
