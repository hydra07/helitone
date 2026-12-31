#include "playlist_page.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "ask.h"
#include "covers.h"
#include "folder.h"
#include "local_play.h"
#include "music_icons.h"
#include "playlist_file.h"
#include "song_page.h"
#include "ui_app_theme.h"
#include "ui_utils.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_shell.h"
#include "playback/playback_service.h"

enum { MENU_RENAME = 1,
	   MENU_DELETE,
	   MENU_REMOVE };

static struct {
	Playlist lists[PLAYLISTS_MOST];
	int list_count;
	RowList all;

	int open; /* the one whose songs are shown; -1: none, but all of them */
	QueueSong* songs;
	int song_count;
	RowList list;

	char playing[512]; /* the song that plays, for this frame */
	bool dirty;
	StatusSign sign;
	char toast[128];
	uint32_t toast_since;
} at;

static void say(const char* text) {
	if (!text)
		return;
	snprintf(at.toast, sizeof(at.toast), "%s", text);
	at.toast_since = SDL_GetTicks();
	at.dirty = true;
}

/* Other rows; the cursor stays where it was, as far as there are so many */
static void other_rows(RowList* rows, int count, const void* id) {
	const int before = rows->selected;
	UIApp_resetListView(rows, count, id);
	rows->selected = before < count ? before : count ? count - 1
													 : 0;
	at.dirty = true;
}

static void read_lists(void) {
	at.list_count = Playlist_list(at.lists, PLAYLISTS_MOST);
	other_rows(&at.all, at.list_count, at.lists);
}

static void read_songs(void) {
	at.song_count = at.songs ? Playlist_read(at.lists[at.open].path, at.songs, QUEUE_MOST) : 0;
	other_rows(&at.list, at.song_count, at.lists[at.open].path);
}

static void open_list(int index) {
	if (!at.songs)
		at.songs = malloc(sizeof(*at.songs) * QUEUE_MOST);
	at.open = index;
	at.list.selected = 0;
	read_songs();
}

/* ------------------------------------------------------------- what is shown */

static void list_row(void* unused, int i, bool selected, RowListRow* row) {
	static char songs[16];
	(void)unused;
	(void)selected;
	snprintf(songs, sizeof(songs), "%d", at.lists[i].songs);
	row->label = at.lists[i].name;
	row->annotation = songs;
}

/* A file's name is shown without its ending, as in the library; others may have a dot in them that belongs there. */
static const char* title_of(const QueueSong* song) {
	static char title[256];
	if (Folder_isSong(song->name))
		Folder_title(song->name, title, sizeof(title));
	else
		snprintf(title, sizeof(title), "%s", song->name);
	return title;
}

static void song_row(void* unused, int i, bool selected, RowListRow* row) {
	(void)unused;
	row->label = title_of(&at.songs[i]);
	row->icon = Icon_get(at.playing[0] && strcmp(at.songs[i].path, at.playing) == 0 ? ICON_NOW : ICON_SONG, selected);
}

static void show_lists(SDL_Surface* screen, bool plays) {
	RowList* rows = &at.all;
	UIApp_beginPage(screen, "Playlists", at.sign);
	rows->font = font.medium;
	rows->count = at.list_count;
	rows->get_row = list_row;
	rows->list_id = at.lists;
	rows->empty_title = "No playlists saved";
	rows->empty_subtitle = "Press A to create a playlist";
	rows->empty_btn_pairs = (char*[]){"B", "BACK", "A", "NEW", NULL};
	rows->hint_pairs = !rows->count ? NULL : plays ? (char*[]){"B", "BACK", "X", "NOW PLAYING", "A", "OPEN", NULL}
												   : (char*[]){"B", "BACK", "A", "OPEN", NULL};
	rows->max_width_override = 0;
	if (rows->count) {
		const Playlist* list = &at.lists[rows->selected];
		char songs[32];
		snprintf(songs, sizeof(songs), TN(list->songs, "%d song", "%d songs"), list->songs);
		UICoverPanel panel = {.title = list->name, .lines = {songs}, .glyph = Icon_get(ICON_LIST, UIKit_palette()->light)};
		rows->max_width_override = UICoverPanel_listWidth(screen);
		(void)look_for_panel(screen, list->path, false, &panel);
		UICoverPanel_render(screen, &panel);
	}
	UIApp_renderListView(rows, screen);
}

static void show_songs(SDL_Surface* screen, bool plays) {
	RowList* rows = &at.list;
	UIApp_beginPage(screen, at.lists[at.open].name, at.sign);
	rows->font = font.medium;
	rows->count = at.song_count;
	rows->get_row = song_row;
	rows->list_id = at.lists[at.open].path;
	rows->empty_title = "This playlist is empty";
	rows->empty_subtitle = "MENU on a song in the library puts it here";
	rows->empty_btn_pairs = (char*[]){"B", "BACK", NULL};
	rows->hint_pairs = !rows->count ? NULL : plays ? (char*[]){"B", "BACK", "X", "NOW PLAYING", "A", "PLAY", NULL}
												   : (char*[]){"B", "BACK", "A", "PLAY", NULL};
	rows->max_width_override = 0;
	if (rows->count) {
		const QueueSong* song = &at.songs[rows->selected];
		char place[64];
		UICoverPanel panel = {.title = title_of(song), .lines = {NULL, place}, .glyph = Icon_get(ICON_SONG, UIKit_palette()->light)};
		snprintf(place, sizeof(place), "%s" UIKit_META_SEP "%d / %d", get_format_name(song->format), rows->selected + 1, rows->count);
		const CoverInfo* info = look_for_panel(screen, song->path, true, &panel);
		if (info && info->title[0]) {
			panel.title = info->title;
			panel.lines[0] = info->artist;
		}
		rows->max_width_override = UICoverPanel_listWidth(screen);
		UICoverPanel_render(screen, &panel);
	}
	UIApp_renderListView(rows, screen);
}

static void show(SDL_Surface* screen) {
	PlaybackSnapshot now;
	const bool plays = LocalPlay_isActive() && PlaybackService_readSnapshot(PlaybackService_global(), &now);
	snprintf(at.playing, sizeof(at.playing), "%s", plays ? now.uri : "");
	(at.open < 0 ? show_lists : show_songs)(screen, plays);
	UIKit_renderToast(screen, at.toast, at.toast_since);
	UIApp_presentFrame(screen);
}

/* ------------------------------------------------------------- changing them */

static void make_list(void) {
	char path[512];
	char* name = Page_askName("Playlist name", NULL);
	at.dirty = true;
	if (name && name[0]) {
		const bool made = Playlist_make(name, path, sizeof(path));
		say(made ? "Playlist created" : Playlist_isName(name) ? "Already exists"
															  : "This name is not possible");
		if (made)
			read_lists();
	}
	free(name);
}

static void rename_list(const Playlist* list) {
	char* name = Page_askName("Rename", list->name);
	at.dirty = true;
	if (name && name[0] && strcmp(name, list->name) != 0) {
		const bool renamed = Playlist_rename(list->path, name);
		say(renamed ? "Playlist renamed" : Playlist_isName(name) ? "Already exists"
																 : "This name is not possible");
		if (renamed) {
			Covers_forget();
			read_lists();
			for (int i = 0; i < at.list_count; i++) /* it has another place now */
				if (strcmp(at.lists[i].name, name) == 0)
					at.all.selected = i;
		}
	}
	free(name);
}

static void menu_chosen(SDL_Surface* screen, int id) {
	at.dirty = true;
	if (id == MENU_REMOVE && at.list.selected < at.song_count) {
		if (Ask_sure(screen, N_("Remove Song?"), at.songs[at.list.selected].name, N_("REMOVE")) && Playlist_remove(at.lists[at.open].path, at.list.selected)) {
			Covers_forget();
			read_songs();
			say("Song removed");
		}
		return;
	}
	if (at.all.selected >= at.list_count)
		return;
	const Playlist* list = &at.lists[at.all.selected];
	if (id == MENU_RENAME) {
		rename_list(list);
	} else if (id == MENU_DELETE && Ask_sure(screen, N_("Delete Playlist?"), list->name, N_("DELETE")) && Playlist_delete(list->path)) {
		Covers_forget();
		read_lists();
		say("Playlist deleted");
	}
}

static int menu_of(MenuItem* items) {
	int count = 0;
	if (at.open < 0 && at.list_count) {
		Page_addChoiceOf(items, &count, 3, "Rename Playlist", MENU_RENAME);
		Page_addChoiceOf(items, &count, 3, "Delete Playlist", MENU_DELETE);
	} else if (at.open >= 0 && at.song_count)
		Page_addChoiceOf(items, &count, 3, "Remove from Playlist", MENU_REMOVE);
	Page_addChoiceOf(items, &count, 3, "Quit App", CHOICE_QUIT);
	return count;
}

/* ------------------------------------------------------------- the page */

/* Back from the song's page the list may be another one: files have gone meanwhile. */
static PageEnd see_song(SDL_Surface* screen) {
	const PageEnd reason = SongPage_run(screen);
	if (at.open >= 0)
		read_songs();
	at.dirty = true;
	return reason;
}

/* What was pressed in the rows. *leaves: the page is left, with what comes back */
static PageEnd act(SDL_Surface* screen, RowListAction action, bool* leaves) {
	const bool x = action.type == ROWLIST_BUTTON && action.btn == KEYS_X;
	if (x && LocalPlay_isActive())
		return see_song(screen);
	if (at.open >= 0) {
		if (action.type == ROWLIST_BACK) {
			at.open = -1;
			read_lists(); /* so many songs are in each */
		} else if (action.type == ROWLIST_ACTIVATED && LocalPlay_playlist(at.lists[at.open].path, at.songs, at.song_count, action.index))
			return see_song(screen);
	} else if (action.type == ROWLIST_BACK) {
		*leaves = true;
	} else if (action.type == ROWLIST_ACTIVATED) {
		open_list(action.index);
	} else if (action.type == ROWLIST_BUTTON && !x) /* Y, or A where there is none yet */
		make_list();
	return PAGE_BACK;
}

static PageEnd run(SDL_Surface* screen) {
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
		const int tab = at.open < 0 ? Page_tabStep() : 0;
		if (tab)
			return tab < 0 ? PAGE_TAB_LEFT : PAGE_TAB_RIGHT;
		RowList* rows = at.open < 0 ? &at.all : &at.list;
		const PageEnd reason = act(screen, RowList_input(rows), &leaves);
		if (leaves || reason == PAGE_QUIT)
			return reason;
		say(LocalPlay_takeFailure());

		Page_tend(&at.dirty, &at.sign);
		Page_tickToast(at.toast, at.toast_since, &at.dirty);
		if (UIApp_pageTransitionNeedsRender() || Covers_poll())
			at.dirty = true;
		if ((at.dirty || RowList_isBusy(rows)) && !Dark_is()) {
			at.dirty = false;
			show(screen);
		}
		Page_wait();
	}
}

PageEnd PlaylistPage_run(SDL_Surface* screen) {
	at.open = -1;
	at.sign = STATUS_NONE;
	Covers_forget(); /* songs are added from other pages */
	read_lists();
	const PageEnd reason = run(screen);
	free(at.songs);
	at.songs = NULL;
	at.song_count = 0;
	return reason;
}
