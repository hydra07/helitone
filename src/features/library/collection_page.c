#include "collection_page.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "covers.h"
#include "folder.h"
#include "folder_page.h"
#include "local_play.h"
#include "module_search.h"
#include "music_icons.h"
#include "music_index.h"
#include "playlist_choice.h"
#include "playlist_file.h"
#include "song_page.h"
#include "ui_utils.h"
#include "nxnet/job.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_media_rows.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_tokens.h"
#include "playback/playback_service.h"

#define KEPT_FILE APP_DATA "/music.txt"
#define QUEUE_FILE APP_DATA "/collection.m3u" /* what was chosen here to play: so it can be gone on with, by the system's player too */
#define NEW_MOST 60
#define LETTERS_FROM 12 /* rows: L1 and R1 go from letter to letter */

typedef enum { TOP,
			   ALBUMS,
			   ARTISTS,
			   GENRES,
			   LATELY,
			   SONGS,
			   ONE_GROUP, /* its albums */
			   GROUP_SONGS,
			   ONE_ALBUM } What;

/* Where one is, and what one came through */
typedef struct {
	What what;
	int of; /* which album or group */
	bool genre;
	int selected, first;
} Level;

enum { MENU_NEXT = 1,
	   MENU_LIST };

static struct {
	Level levels[5];
	int depth;
	MusicIndex* music;
	int* albums; /* of the group that is open */
	int album_count;
	bool dirty;
	StatusSign sign;
	char playing[512], toast[128];
	uint32_t toast_since;
} at;

static void say(const char* text) {
	if (!text)
		return;
	snprintf(at.toast, sizeof(at.toast), "%s", text);
	at.toast_since = SDL_GetTicks();
	at.dirty = true;
}

/* ------------------------------------------------------------- looking through the card */

typedef struct {
	const MusicIndex* before; /* NULL: only what was kept is read */
	bool looks;
	MusicIndex* made;
	volatile int done;
} Look;

static Job* looking;
static Look* look; /* its data, as long as it is there: only `done` is read */

static void look_through(void* data, volatile bool* stop) {
	Look* l = data;
	Thread_inBackground();
	if (!l->looks) {
		l->made = MusicIndex_read(KEPT_FILE);
		return;
	}
	l->made = MusicIndex_look(l->before, MUSIC_FOLDER, stop, &l->done);
	if (l->made && MusicIndex_same(l->before, l->made)) {
		MusicIndex_free(l->made);
		l->made = NULL;
	} else if (l->made) {
		(void)MusicIndex_keep(l->made, KEPT_FILE);
	}
}

static void drop_look(void* data) {
	Look* l = data;
	MusicIndex_free(l->made);
	free(l);
}

static uint32_t look_since;

static bool takes_long(void) {
	return SDL_GetTicks() - look_since > 350;
}

static void start(bool looks) {
	Look* l = calloc(1, sizeof(*l));
	if (!l || looking) {
		free(l);
		return;
	}
	l->looks = looks;
	l->before = at.music;
	look = l;
	looking = Job_start(look_through, l, drop_look);
	look_since = SDL_GetTicks();
	if (!looking)
		look = NULL;
}

/* What has come takes the place of what is there; not under somebody who is in the middle of it, for its numbers are others. */
static void take(void) {
	if (!looking || !Job_done(looking) || at.depth > 1)
		return;
	Look* l = Job_take(&looking);
	look = NULL;
	if (l->made) {
		MusicIndex_free(at.music);
		at.music = l->made;
		l->made = NULL;
		at.dirty = true;
	}
	const bool kept = !l->looks;
	drop_look(l);
	if (kept)
		start(true);
}

void CollectionPage_quit(void) {
	Job_leave(&looking);
	look = NULL;
	free(at.albums);
	at.albums = NULL;
}

/* ------------------------------------------------------------- what is in a level */

static const char* const titles[] = {N_("Collection"), N_("Albums"), N_("Artists"), N_("Genres"), N_("Lately Added"), N_("All Songs")};

/* What the first page leads to; without what nobody's tags say */
static int find_tops(What tops[5]) {
	const MusicIndex* m = at.music;
	int count = 0;
	if (!m || !m->song_count)
		return 0;
	tops[count++] = ALBUMS;
	if (m->artist_count)
		tops[count++] = ARTISTS;
	if (m->genre_count)
		tops[count++] = GENRES;
	tops[count++] = LATELY;
	tops[count++] = SONGS;
	return count;
}

static Level* level(void) {
	return &at.levels[at.depth - 1];
}

static const MusicGroup* group_of(const Level* l) {
	return l->genre ? &at.music->genres[l->of] : &at.music->artists[l->of];
}

static int row_count(void) {
	const Level* l = level();
	const MusicIndex* m = at.music;
	What tops[5];
	switch (l->what) {
	case TOP:
		return find_tops(tops);
	case ALBUMS:
		return m->album_count;
	case ARTISTS:
		return m->artist_count;
	case GENRES:
		return m->genre_count;
	case LATELY:
		return m->album_count < NEW_MOST ? m->album_count : NEW_MOST;
	case SONGS:
		return m->song_count;
	case ONE_GROUP:
		return at.album_count + 1;
	case GROUP_SONGS:
		return group_of(l)->count;
	case ONE_ALBUM:
		return m->albums[l->of].count;
	}
	return 0;
}

static bool has_songs(void) {
	return level()->what == SONGS || level()->what == GROUP_SONGS || level()->what == ONE_ALBUM;
}

/* The song in a row of such a level */
static const MusicSong* song_at(int row) {
	const Level* l = level();
	const MusicIndex* m = at.music;
	if (row < 0 || row >= row_count() || !has_songs())
		return NULL;
	return &m->songs[l->what == SONGS ? m->by_title[row] : l->what == ONE_ALBUM ? m->by_album[m->albums[l->of].first + row]
													   : l->genre				? m->by_genre[group_of(l)->first + row]
																				: m->by_artist[group_of(l)->first + row]];
}

/* The album in a row of the others; -1: it is none */
static int album_at(int row) {
	const Level* l = level();
	return l->what == ALBUMS ? row : l->what == LATELY	? at.music->newest[row]
								 : l->what == ONE_GROUP ? (row ? at.albums[row - 1] : -1)
														: -1;
}

static void find_albums(const Level* l) {
	const MusicGroup* g = group_of(l);
	const int* order = l->genre ? at.music->by_genre : at.music->by_artist;
	free(at.albums);
	at.albums = malloc(sizeof(int) * (size_t)(g->albums ? g->albums : 1));
	at.album_count = 0;
	for (int i = 0; at.albums && i < g->count; i++) {
		const int album = at.music->album_of[order[g->first + i]];
		if (at.album_count < g->albums && (!at.album_count || at.albums[at.album_count - 1] != album))
			at.albums[at.album_count++] = album;
	}
}

static void go_in(What what, int of, bool genre) {
	if (at.depth == (int)(sizeof(at.levels) / sizeof(at.levels[0])))
		return;
	at.levels[at.depth++] = (Level){.what = what, .of = of, .genre = genre};
	if (what == ONE_GROUP)
		find_albums(level());
	at.dirty = true;
}

/* ------------------------------------------------------------- what is shown */

static const char* album_title(const MusicAlbum* a) {
	return a->title[0] ? a->title : T("Songs without an album");
}

static const MusicSong* first_song(const MusicAlbum* a) {
	return &at.music->songs[at.music->by_album[a->first]];
}

/* A song's picture as a row has it, or one made of its folder's name */
static SDL_Surface* picture_of(const MusicSong* song, int side, int radius) {
	const CoverInfo* cover = Covers_look(song->path, side, radius);
	return !cover ? NULL : cover->image ? cover->image
										: folder_cover(song->path, side);
}

static void about_album(const MusicAlbum* a, char* text, size_t size, bool counts) {
	size_t n = (size_t)snprintf(text, size, "%s", a->artist[0] ? a->artist : a->title[0] ? T("Several artists")
																						 : "");
	if (a->year && n < size)
		n += (size_t)snprintf(text + n, size - n, "%s%d", n ? UIKit_META_SEP : "", a->year);
	if (counts && n < size) {
		n += (size_t)snprintf(text + n, size - n, "%s", n ? UIKit_META_SEP : "");
		snprintf(text + n, size - n, TN(a->count, "%d song", "%d songs"), a->count);
	}
}

static void about_group(const MusicGroup* g, char* text, size_t size) {
	const size_t n = (size_t)snprintf(text, size, TN(g->albums, "%d album", "%d albums"), g->albums);
	if (n + 4 < size) {
		snprintf(text + n, size - n, "%s", UIKit_META_SEP);
		snprintf(text + strlen(text), size - strlen(text), TN(g->count, "%d song", "%d songs"), g->count);
	}
}

static void show_top_row(What what, UIMediaRow* row) {
	static char text[64];
	const MusicIndex* m = at.music;
	const MusicAlbum* last = &m->albums[m->newest[0]];
	const int count = what == ALBUMS ? m->album_count : what == ARTISTS ? m->artist_count
													: what == GENRES	? m->genre_count
																		: m->song_count;
	const int song = what == ARTISTS ? m->by_artist[0] : what == GENRES ? m->by_genre[0]
													 : what == LATELY	? m->by_album[last->first]
													 : what == SONGS	? m->by_title[0]
																		: m->by_album[0];
	row->title = T(titles[what]);
	if (what == LATELY)
		snprintf(text, sizeof(text), "%s", album_title(last));
	else
		snprintf(text, sizeof(text), "%d", count);
	row->text = text;
	row->picture = picture_of(&m->songs[song], UIApp_mediaPictureSide(), UI_RADIUS_THUMB);
}

/* Its songs are not all by whom it says */
static bool names_artists(const MusicAlbum* a) {
	for (int i = 0; i < a->count; i++)
		if (!a->artist[0] || strcmp(a->artist, at.music->songs[at.music->by_album[a->first + i]].artist) != 0)
			return true;
	return false;
}

static void show_song_row(const MusicSong* s, UIMediaRow* row) {
	static char title[300];
	const Level* l = level();
	const bool album = l->what == ONE_ALBUM;
	const MusicAlbum* of = album ? &at.music->albums[l->of] : NULL;
	snprintf(title, sizeof(title), album && s->track ? "%02d %s" : "%2$s", s->track, s->title);
	row->title = title;
	/* what the page does not say already */
	row->text = l->what == GROUP_SONGS && !l->genre ? s->album : !album || !of->artist[0] || strcmp(of->artist, s->artist) != 0 ? s->artist
																																: "";
	const bool plays = at.playing[0] && strcmp(s->path, at.playing) == 0;
	if (album && !names_artists(of)) /* there is no second line for a word */
		row->marks[0] = plays ? Icon_get(ICON_NOW, UIKit_palette()->light) : NULL;
	else
		row->chip = plays ? "NOW PLAYING" : NULL;
	row->pictures = !album;
	if (!album)
		row->picture = picture_of(s, UIApp_mediaPictureSide(), UI_RADIUS_THUMB);
}

static void show_row(void* unused, int i, UIMediaRow* row) {
	static char text[300];
	const Level* l = level();
	(void)unused;
	row->pictures = true;
	What tops[5];
	if (l->what == TOP) {
		(void)find_tops(tops);
		show_top_row(tops[i], row);
	} else if (has_songs()) {
		show_song_row(song_at(i), row);
	} else if (l->what == ARTISTS || l->what == GENRES) {
		const MusicGroup* g = l->what == GENRES ? &at.music->genres[i] : &at.music->artists[i];
		about_group(g, text, sizeof(text));
		row->title = g->name;
		row->text = text;
		row->picture = picture_of(&at.music->songs[(l->what == GENRES ? at.music->by_genre : at.music->by_artist)[g->first]], UIApp_mediaPictureSide(), UI_RADIUS_THUMB);
	} else if (album_at(i) < 0) {
		const MusicGroup* g = group_of(l);
		snprintf(text, sizeof(text), TN(g->count, "%d song", "%d songs"), g->count);
		row->title = T("All Songs");
		row->text = text;
		row->icon = Icon_get(ICON_LIST, UIKit_palette()->light);
	} else {
		const MusicAlbum* a = &at.music->albums[album_at(i)];
		about_album(a, text, sizeof(text), false);
		row->title = album_title(a);
		row->text = text;
		row->picture = picture_of(first_song(a), UIApp_mediaPictureSide(), UI_RADIUS_THUMB);
	}
}

static const char* title_of_page(void) {
	const Level* l = level();
	return l->what == ONE_ALBUM ? album_title(&at.music->albums[l->of]) : l->what == ONE_GROUP || l->what == GROUP_SONGS ? group_of(l)->name
																														 : titles[l->what];
}

static bool has_letters(void) {
	const What what = level()->what;
	return (what == ALBUMS || what == ARTISTS || what == GENRES || what == SONGS) && row_count() >= LETTERS_FROM;
}

/* Nothing is known yet, or there is nothing */
static void show_nothing(SDL_Surface* screen) {
	char text[80];
	if (!looking) {
		UIKit_renderEmptyPage(screen, UI_GLYPH_LIBRARY, "No music files found", "Add music to /Music on your SD card", (char*[]){"B", "BACK", NULL});
		return;
	}
	if (!takes_long()) { /* most often it is there before that could be read */
		UIKit_renderHintStrip(screen, (char*[]){"B", "BACK", NULL});
		return;
	}
	const int done = look ? __atomic_load_n(&look->done, __ATOMIC_RELAXED) : 0;
	snprintf(text, sizeof(text), TN(done, "%d song so far", "%d songs so far"), done);
	UIKit_renderEmptyPage(screen, UI_GLYPH_LIBRARY, "Reading what your music is called", done ? text : "Only the first time; after that only new songs", (char*[]){"B", "BACK", NULL});
}

static void show(SDL_Surface* screen) {
	PlaybackSnapshot now;
	const bool plays = LocalPlay_isActive() && PlaybackService_readSnapshot(PlaybackService_global(), &now);
	Level* l = level();
	const int count = row_count();
	snprintf(at.playing, sizeof(at.playing), "%s", plays ? now.uri : "");
	UIApp_beginPage(screen, title_of_page(), at.sign);
	if (!count) {
		show_nothing(screen);
	} else {
		char text[300], about[64];
		UIMediaHead head = {0};
		if (l->what == ONE_ALBUM) {
			const MusicAlbum* a = &at.music->albums[l->of];
			about_album(a, text, sizeof(text), false);
			snprintf(about, sizeof(about), TN(a->count, "%d song", "%d songs"), a->count);
			head = (UIMediaHead){picture_of(first_song(a), DP(84), UI_RADIUS_PICTURE), album_title(a), text, about};
		}
		l->selected = l->selected < count ? l->selected : count - 1;
		char* what = has_songs() ? "PLAY" : "OPEN";
		char* hints[12] = {"B", "BACK"};
		int n = 2;
		if (has_letters())
			hints[n++] = "L1/R1", hints[n++] = "LETTER";
		if (plays)
			hints[n++] = "X", hints[n++] = "NOW PLAYING";
		else if (l->what == TOP)
			hints[n++] = "Y", hints[n++] = "SEARCH";
		hints[n++] = "A", hints[n++] = what;
		const UIMediaList list = {.id = (const void*)(intptr_t)(l->what * 100000 + l->of * 2 + l->genre + 1), .count = count, .selected = l->selected, .first = &l->first, .row = show_row, .head = head.title ? &head : NULL, .one_line = l->what == ONE_ALBUM && !names_artists(&at.music->albums[l->of]), .hints = hints};
		UIApp_renderMediaList(screen, &list);
	}
	if (at.toast[0])
		UIKit_renderToast(screen, at.toast, at.toast_since);
	UIApp_presentFrame(screen);
}

/* ------------------------------------------------------------- what is done */

static PageEnd see_song(SDL_Surface* screen) {
	const PageEnd reason = SongPage_run(screen);
	at.dirty = true;
	return reason;
}

/* All songs of this list, as far as a queue has room for them around the one that was chosen */
static PageEnd play(SDL_Surface* screen, int row) {
	const int all = row_count(), from = all <= QUEUE_MOST || row < QUEUE_MOST / 2 ? 0 : row + QUEUE_MOST / 2 > all ? all - QUEUE_MOST
																												   : row - QUEUE_MOST / 2;
	const int count = all - from < QUEUE_MOST ? all - from : QUEUE_MOST;
	QueueSong* songs = malloc(sizeof(*songs) * (size_t)count);
	bool plays = false;
	for (int i = 0; songs && i < count; i++) {
		const MusicSong* s = song_at(from + i);
		songs[i] = (QueueSong){.format = AUDIO_FORMAT_UNKNOWN};
		snprintf(songs[i].path, sizeof(songs[i].path), "%s", s->path);
		snprintf(songs[i].name, sizeof(songs[i].name), "%s", s->title);
	}
	if (songs) {
		(void)Playlist_set(QUEUE_FILE, songs, count);
		plays = LocalPlay_playlist(QUEUE_FILE, songs, count, row - from);
	}
	free(songs);
	return plays ? see_song(screen) : PAGE_BACK;
}

static PageEnd activate(SDL_Surface* screen) {
	What tops[5];
	const Level l = *level();
	const int row = l.selected;
	if (has_songs())
		return play(screen, row);
	if (l.what == TOP) {
		(void)find_tops(tops);
		go_in(tops[row], 0, false);
	} else if (l.what == ARTISTS || l.what == GENRES) {
		const bool genre = l.what == GENRES;
		const MusicGroup* g = genre ? &at.music->genres[row] : &at.music->artists[row];
		go_in(g->albums > 1 ? ONE_GROUP : GROUP_SONGS, row, genre);
	} else if (album_at(row) < 0) {
		go_in(GROUP_SONGS, l.of, l.genre);
	} else {
		go_in(ONE_ALBUM, album_at(row), false);
	}
	return PAGE_BACK;
}

static const char* name_at(int row) {
	const What what = level()->what;
	return what == ALBUMS ? at.music->albums[row].title : what == ARTISTS ? at.music->artists[row].name
													  : what == GENRES	  ? at.music->genres[row].name
																		  : at.music->songs[at.music->by_title[row]].title;
}

/* To the first one of the next letter, or of this one, or of the one before */
static void to_letter(int by) {
	Level* l = level();
	const int count = row_count();
	const char here = MusicIndex_initial(name_at(l->selected));
	int row = l->selected;
	if (by > 0) {
		while (row < count - 1 && MusicIndex_initial(name_at(row)) == here)
			row++;
	} else if (row > 0) {
		const char before = MusicIndex_initial(name_at(row - 1));
		for (row--; row > 0 && MusicIndex_initial(name_at(row - 1)) == before;)
			row--;
	}
	at.dirty |= row != l->selected;
	l->selected = row;
}

static void menu_chosen(SDL_Surface* screen, int id) {
	const MusicSong* s = song_at(level()->selected);
	at.dirty = true;
	if (!s)
		return;
	if (id == MENU_NEXT && LocalPlay_addNext(s->path, s->title))
		say("It comes after this song");
	else if (id == MENU_LIST)
		say(PlaylistChoice_run(screen, s->path, s->title, false));
}

static int menu_of(MenuItem* items) {
	int count = 0;
	if (at.music && song_at(level()->selected)) {
		if (LocalPlay_hasQueue())
			Page_addChoiceOf(items, &count, 3, "Play Next", MENU_NEXT);
		Page_addChoiceOf(items, &count, 3, "Add to Playlist", MENU_LIST);
	}
	Page_addChoiceOf(items, &count, 3, "Quit App", CHOICE_QUIT);
	return count;
}

/* ------------------------------------------------------------- the page */

/* What was pressed. *leaves: the page is left, with what comes back */
static PageEnd act(SDL_Surface* screen, bool* leaves) {
	Level* l = level();
	const int count = row_count(), step = Page_tabStep();
	if (step && l->what == TOP) {
		*leaves = true;
		return step < 0 ? PAGE_TAB_LEFT : PAGE_TAB_RIGHT;
	}
	if (step && has_letters()) {
		to_letter(step);
	} else if (count && UIApp_navigateRows(&l->selected, count)) {
		at.dirty = true;
	} else if (Keys_wentDown(KEYS_B)) {
		*leaves = at.depth == 1;
		at.depth -= at.depth > 1;
		if (!*leaves && level()->what == ONE_GROUP)
			find_albums(level());
		at.dirty = true;
	} else if (Keys_wentDown(KEYS_X) && LocalPlay_isActive()) {
		return see_song(screen);
	} else if (Keys_wentDown(KEYS_Y)) {
		const PageEnd after = SearchModule_run(screen, SEARCH_CARD);
		Keys_forget();
		at.dirty = true;
		return after == PAGE_QUIT ? after : PAGE_BACK;
	} else if (count && Keys_wentDown(KEYS_A)) {
		return activate(screen);
	}
	return PAGE_BACK;
}

PageEnd CollectionPage_run(SDL_Surface* screen) {
	int said = -1;
	at.sign = STATUS_NONE;
	at.depth = 1;
	at.levels[0].what = TOP;
	at.dirty = true;
	Covers_forget(); /* files may have come and gone since the last visit */
	start(at.music != NULL);
	while (1) {
		bool leaves = false;
		Keys_poll();
		MenuItem items[3];
		const int count = menu_of(items);
		const PageInput global = Page_input(screen, &at.sign, 0, items, count, false);
		if (global.leave)
			return PAGE_QUIT;
		at.dirty |= global.dirty;
		if (global.chosen)
			menu_chosen(screen, global.chosen);
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}
		const PageEnd reason = act(screen, &leaves);
		if (leaves || reason == PAGE_QUIT)
			return reason;
		say(LocalPlay_takeFailure());
		take();
		if (!row_count() && look) { /* how far it is */
			const int done = takes_long() ? __atomic_load_n(&look->done, __ATOMIC_RELAXED) / 10 : -1;
			at.dirty |= done != said;
			said = done;
		}
		Page_tend(&at.dirty, &at.sign);
		Page_tickToast(at.toast, at.toast_since, &at.dirty);
		if (UIApp_pageTransitionNeedsRender() || Covers_poll())
			at.dirty = true;
		if (at.dirty && !Dark_is()) {
			at.dirty = false;
			show(screen);
		}
		Page_wait();
	}
}
