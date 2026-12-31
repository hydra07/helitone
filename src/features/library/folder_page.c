#include "folder_page.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "platform/platform.h"
#include "ask.h"
#include "covers.h"
#include "folder.h"
#include "local_play.h"
#include "module_search.h"
#include "music_icons.h"
#include "playlist_choice.h"
#include "receive_page.h"
#include "song_page.h"
#include "ui_app_theme.h"
#include "ui_utils.h"
#include "nxui/app/ui_cover_panel.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_typing.h"
#include "playback/playback_service.h"

#define THROUGH_MOST 8 /* folders in folders that are gone through at once */

enum { MENU_NEXT = 1,
	   MENU_RENAME,
	   MENU_DELETE,
	   MENU_LIST,
	   MENU_RECEIVE };

/* The rows: the way up, unless this is the top; what is in the folder; and all of it, when there are folders in it. */
typedef enum { ROW_ABOVE,
			   ROW_ENTRY,
			   ROW_ALL } RowKind;

static struct {
	char path[512]; /* "": it was not open yet */
	Folder folder;
	RowList list;
	char focus[512];   /* what one was on in the folder before */
	char wanted[512];  /* FolderPage_show */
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

/* ------------------------------------------------------------- the rows */

static bool is_top(void) {
	return strcmp(at.path, MUSIC_FOLDER) == 0;
}

static int row_count(void) {
	return !is_top() + at.folder.count + (at.folder.folders > 0);
}

static RowKind kind_of(int row) {
	const int entry = row - !is_top();
	return entry < 0 ? ROW_ABOVE : entry < at.folder.count ? ROW_ENTRY
														   : ROW_ALL;
}

static const FolderEntry* entry_of(int row) {
	return row >= 0 && row < row_count() && kind_of(row) == ROW_ENTRY ? &at.folder.entries[row - !is_top()] : NULL;
}

/* Of the entry, or of the folder itself for the two others */
static void path_of(int row, char* path, size_t size) {
	const FolderEntry* entry = entry_of(row);
	snprintf(path, size, entry ? "%s/%s" : "%s", at.path, entry ? entry->name : "");
}

static void label_of(int row, char* label, size_t size) {
	const FolderEntry* entry = entry_of(row);
	if (!entry)
		snprintf(label, size, "%s", kind_of(row) == ROW_ABOVE ? T("Folder above") : T("Play All"));
	else if (entry->is_folder)
		snprintf(label, size, "%s", entry->name);
	else
		Folder_title(entry->name, label, size);
}

static void put_cursor_on(const char* path) {
	char other[512];
	for (int i = 0; i < row_count(); i++) {
		path_of(i, other, sizeof(other));
		if (entry_of(i) && strcmp(other, path) == 0)
			at.list.selected = i;
	}
}

static void remember_focus(void) {
	if (entry_of(at.list.selected))
		path_of(at.list.selected, at.focus, sizeof(at.focus));
}

/* Down into a folder the cursor is on its first entry, for B is the way back; going up it is on the folder one comes
 * from, and in the same folder again where it was. */
static void open_folder(const char* path) {
	char other[512];
	const size_t length = strlen(path);
	snprintf(other, sizeof(other), "%s", path); /* it may be the one that is open */
	if (strncmp(at.path, path, length) == 0 && at.path[length] == '/')
		snprintf(at.focus, sizeof(at.focus), "%s", at.path);
	else
		remember_focus();
	snprintf(at.path, sizeof(at.path), "%s", other);
	Folder_free(&at.folder);
	(void)Folder_read(&at.folder, at.path, true);
	UIApp_resetListView(&at.list, row_count(), at.folder.entries);
	at.list.selected = !is_top() && row_count() > 1;
	put_cursor_on(at.focus);
	at.dirty = true;
}

static bool has_one_folder(const Folder* folder) {
	return folder->count == 1 && folder->folders == 1;
}

/* Down to where there is something to choose: a folder that has nothing but another one is no page of its own. */
static void enter_folder(const char* path) {
	char below[512];
	open_folder(path);
	for (int i = 0; i < THROUGH_MOST && !is_top() && has_one_folder(&at.folder); i++) {
		if (snprintf(below, sizeof(below), "%s/%s", at.path, at.folder.entries[0].name) >= (int)sizeof(below))
			break;
		open_folder(below);
	}
}

/* B: back over those. The row "Folder above" is one step only, so that they can be seen, and renamed. */
static void leave_folder(void) {
	char above[512];
	Folder_above(at.path, above, sizeof(above));
	open_folder(above);
	for (int i = 0; i < THROUGH_MOST && !is_top() && has_one_folder(&at.folder); i++) {
		Folder_above(at.path, above, sizeof(above));
		open_folder(above);
	}
}

static void open_wanted(void) {
	char folder[512];
	if (at.wanted[0])
		Folder_above(at.wanted, folder, sizeof(folder));
	open_folder(at.wanted[0] ? folder : at.path[0] ? at.path
												   : MUSIC_FOLDER);
	if (at.wanted[0])
		put_cursor_on(at.wanted);
	at.wanted[0] = '\0';
}

void FolderPage_show(const char* path) {
	snprintf(at.wanted, sizeof(at.wanted), "%s", path);
}

/* ------------------------------------------------------------- what is shown */

static void get_row(void* unused, int i, bool selected, RowListRow* row) {
	static char label[256];
	char path[512];
	const FolderEntry* entry = entry_of(i);
	(void)unused;
	label_of(i, label, sizeof(label));
	path_of(i, path, sizeof(path));
	row->label = label;
	row->icon = Icon_get(kind_of(i) == ROW_ALL ? ICON_LIST : !entry || entry->is_folder					  ? ICON_FOLDER
														 : at.playing[0] && strcmp(path, at.playing) == 0 ? ICON_NOW
																										  : ICON_SONG,
						 selected);
}

/* The panel beside the rows is about the one the cursor is on, or else about the folder itself. */
static void show_panel(SDL_Surface* screen) {
	const int row = at.list.selected;
	const FolderEntry* entry = entry_of(row);
	const bool song = entry && !entry->is_folder;
	char path[512], name[256], lines[2][300] = {"", ""};
	UICoverPanel panel = {.title = name, .lines = {lines[0], lines[1]}, .glyph = Icon_get(song ? ICON_SONG : ICON_FOLDER, UIKit_palette()->light)};
	path_of(row, path, sizeof(path));
	const CoverInfo* info = look_for_panel(screen, path, song, &panel);
	if (song) {
		const int number = row - !is_top() - at.folder.folders + 1, count = at.folder.count - at.folder.folders;
		Folder_title(entry->name, name, sizeof(name));
		if (info && info->title[0])
			snprintf(name, sizeof(name), "%s", info->title);
		snprintf(lines[0], sizeof(lines[0]), "%s", info ? info->artist : "");
		snprintf(lines[1], sizeof(lines[1]), "%s" UIKit_META_SEP "%d / %d", get_format_name(entry->format), number, count);
	} else {
		int line = 0;
		snprintf(name, sizeof(name), "%s", !entry && is_top() ? T("Library") : Folder_nameOf(path));
		if (info && info->songs > 0)
			snprintf(lines[line++], sizeof(lines[0]), TN(info->songs, "%d song", "%d songs"), info->songs);
		if (info && info->folders > 0)
			snprintf(lines[line], sizeof(lines[0]), TN(info->folders, "%d folder", "%d folders"), info->folders);
	}
	UICoverPanel_render(screen, &panel);
}

static void show(SDL_Surface* screen) {
	const bool plays = LocalPlay_isActive();
	RowList* list = &at.list;
	at.playing[0] = '\0';
	if (plays) {
		PlaybackSnapshot now;
		if (PlaybackService_readSnapshot(PlaybackService_global(), &now))
			snprintf(at.playing, sizeof(at.playing), "%s", now.uri);
	}
	UIApp_beginPage(screen, is_top() ? N_("Library") : Folder_nameOf(at.path), at.sign);
	list->font = font.medium;
	list->count = row_count();
	list->get_row = get_row;
	list->list_id = at.folder.entries;
	if (list->count) {
		if (list->selected >= list->count)
			list->selected = list->count - 1;
		const FolderEntry* entry = entry_of(list->selected);
		char* what = kind_of(list->selected) == ROW_ABOVE || (entry && entry->is_folder) ? "OPEN" : "PLAY";
		list->hint_pairs = plays ? (char*[]){"B", "BACK", "X", "NOW PLAYING", "Y", "SEARCH", "A", what, NULL} : (char*[]){"B", "BACK", "Y", "SEARCH", "A", what, NULL};
		list->max_width_override = UICoverPanel_listWidth(screen);
		show_panel(screen);
		UIApp_renderListView(list, screen);
	} else
		UIKit_renderEmptyPage(screen, UI_GLYPH_LIBRARY, "No music files found", "Copy some from a phone, or into Music on the card", (char*[]){"B", "BACK", "Y", "SEARCH", "A", "COPY BY WI-FI", NULL});
	if (at.toast[0])
		UIKit_renderToast(screen, at.toast, at.toast_since);
	UIApp_presentFrame(screen);
}

/* ------------------------------------------------------------- changing what is there */

/* The ending of a song's file stays, and is not asked about. */
static void rename_entry(const FolderEntry* entry, const char* path) {
	char now[256], other[1024];
	const char* ending = entry->is_folder ? NULL : strrchr(entry->name, '.');
	ending = ending ? ending : "";
	snprintf(now, sizeof(now), "%.*s", (int)(strlen(entry->name) - strlen(ending)), entry->name);
	char* name = Page_askName("Rename", now);
	const size_t length = name ? strlen(name) : 0, most = strlen(now) > UI_TYPING_MOST ? length : sizeof(now); /* it was cut there */
	if (length && !strchr(name, '/') && strncmp(name, now, most) != 0) {
		const bool has_ending = length >= strlen(ending) && strcasecmp(name + length - strlen(ending), ending) == 0;
		snprintf(other, sizeof(other), "%s/%s%s", at.path, name, has_ending ? "" : ending);
		if (access(other, F_OK) == 0)
			say("Already exists");
		else if (rename(path, other) != 0)
			say("Rename failed");
		else {
			say(entry->is_folder ? "Folder renamed" : "File renamed");
			Covers_forget();
			open_folder(at.path);
			put_cursor_on(other);
		}
	}
	free(name);
}

static void delete_entry(SDL_Surface* screen, const FolderEntry* entry, const char* path) {
	const bool folder = entry->is_folder;
	const int row = at.list.selected;
	if (!Ask_sure(screen, folder ? "Delete Folder?" : "Delete File?", entry->name, N_("DELETE")))
		return;
	if (!Folder_remove(path)) {
		say("Delete failed");
		return;
	}
	say(folder ? "Folder deleted" : "File deleted");
	Covers_forget();
	open_folder(at.path);
	at.list.selected = row < row_count() ? row : row_count() ? row_count() - 1
															 : 0; /* on the one that has moved up */
}

/* Into the folder that is open; what comes to the first one gets a folder of its own there. */
static PageEnd receive(SDL_Surface* screen) {
	char folder[600];
	int came = 0;
	snprintf(folder, sizeof(folder), is_top() ? "%s/" RECEIVE_FOLDER : "%s", at.path);
	const PageEnd reason = ReceivePage_run(screen, folder, &came);
	if (came) {
		const bool top = is_top();
		Covers_forget();
		open_folder(at.path);
		if (top)
			put_cursor_on(folder);
	}
	at.dirty = true;
	return reason;
}

static void menu_chosen(SDL_Surface* screen, int id) {
	char path[512];
	const FolderEntry* entry = entry_of(at.list.selected);
	if (!entry)
		return;
	path_of(at.list.selected, path, sizeof(path));
	at.dirty = true;
	if (id == MENU_NEXT && LocalPlay_addNext(path, entry->name))
		say("It comes after this song");
	else if (id == MENU_RENAME)
		rename_entry(entry, path);
	else if (id == MENU_DELETE)
		delete_entry(screen, entry, path);
	else if (id == MENU_LIST)
		say(PlaylistChoice_run(screen, path, entry->name, entry->is_folder));
}

static int menu_of(MenuItem* items) {
	const FolderEntry* entry = entry_of(at.list.selected);
	int count = 0;
	if (entry) {
		if (!entry->is_folder && LocalPlay_hasQueue())
			Page_addChoiceOf(items, &count, 6, "Play Next", MENU_NEXT);
		if (!strchr(entry->name, '/')) { /* a song of an album in one file has none of its own */
			Page_addChoiceOf(items, &count, 6, entry->is_folder ? "Rename Folder" : "Rename File", MENU_RENAME);
			Page_addChoiceOf(items, &count, 6, entry->is_folder ? "Delete Folder" : "Delete File", MENU_DELETE);
		}
		Page_addChoiceOf(items, &count, 6, entry->is_folder ? "Add Folder to Playlist" : "Add to Playlist", MENU_LIST);
	}
	Page_addChoiceOf(items, &count, 6, "Copy Songs by Wi-Fi", MENU_RECEIVE);
	Page_addChoiceOf(items, &count, 6, "Quit App", CHOICE_QUIT);
	return count;
}

/* ------------------------------------------------------------- the page */

/* The song's page, and back from there on the song that plays if this is its folder */
static PageEnd see_song(SDL_Surface* screen) {
	char path[512];
	const PageEnd reason = SongPage_run(screen);
	LocalPlay_path(path, sizeof(path));
	put_cursor_on(path);
	at.dirty = true;
	return reason;
}

static PageEnd activate(SDL_Surface* screen, int row) {
	const FolderEntry* entry = entry_of(row);
	char path[512];
	path_of(row, path, sizeof(path));
	if (kind_of(row) == ROW_ABOVE)
		Folder_above(at.path, path, sizeof(path));
	if (kind_of(row) == ROW_ABOVE || (entry && entry->is_folder)) {
		entry ? enter_folder(path) : open_folder(path);
		return PAGE_BACK;
	}
	return LocalPlay_folder(at.path, entry ? path : NULL) ? see_song(screen) : PAGE_BACK;
}

PageEnd FolderPage_run(SDL_Surface* screen) {
	PageEnd reason = PAGE_BACK;
	at.sign = STATUS_NONE;
	Dark_end();
	Dark_callOff();
	Dark_touched();
	Folder_make(MUSIC_FOLDER);
	Covers_forget(); /* files may have come and gone since the last visit */
	open_wanted();

	while (1) {
		Keys_poll();
		MenuItem items[6];
		const int count = menu_of(items);
		const PageInput global = Page_input(screen, &at.sign, 0, items, count, false);
		if (global.leave) {
			reason = PAGE_QUIT;
			break;
		}
		at.dirty |= global.dirty;
		if (global.chosen == MENU_RECEIVE) {
			if (receive(screen) == PAGE_QUIT) {
				reason = PAGE_QUIT;
				break;
			}
			continue;
		}
		if (global.chosen)
			menu_chosen(screen, global.chosen);
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}

		const int tab = is_top() ? Page_tabStep() : 0;
		if (tab) {
			reason = tab < 0 ? PAGE_TAB_LEFT : PAGE_TAB_RIGHT;
			break;
		}
		const RowListAction action = RowList_input(&at.list);
		PageEnd after = PAGE_BACK;
		if (action.type == ROWLIST_BACK && is_top())
			break;
		if (action.type == ROWLIST_BACK) {
			leave_folder();
		} else if (action.type == ROWLIST_ACTIVATED) {
			after = activate(screen, action.index);
		} else if (action.type == ROWLIST_BUTTON && action.btn == KEYS_A) { /* there is nothing yet */
			after = receive(screen);
		} else if (action.type == ROWLIST_BUTTON && action.btn == KEYS_X && LocalPlay_isActive()) {
			after = see_song(screen);
		} else if (action.type == ROWLIST_BUTTON && action.btn == KEYS_Y) {
			after = SearchModule_run(screen, SEARCH_CARD);
			Covers_forget();
			if (at.wanted[0]) /* one of the card was played: it is seen where it is */
				open_wanted();
			Keys_forget();
			at.dirty = true;
		}
		if (after == PAGE_QUIT) {
			reason = after;
			break;
		}
		say(LocalPlay_takeFailure());

		Page_tend(&at.dirty, &at.sign);
		Page_tickToast(at.toast, at.toast_since, &at.dirty);
		if (UIApp_pageTransitionNeedsRender() || Covers_poll())
			at.dirty = true;
		if ((at.dirty || RowList_isBusy(&at.list)) && !Dark_is()) {
			at.dirty = false;
			show(screen);
		}
		Page_wait();
	}
	remember_focus();
	Folder_free(&at.folder);
	return reason;
}
