#include "playlist_choice.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "covers.h"
#include "page.h"
#include "player.h"
#include "playlist_file.h"
#include "ui_app_theme.h"
#include "ui_utils.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_shell.h"

static Playlist lists[PLAYLISTS_MOST];
static int list_count;

static void get_row(void* unused, int i, bool selected, RowListRow* row) {
	static char songs[16];
	(void)unused;
	(void)selected;
	if (i == 0) {
		row->label = T("New playlist...");
		return;
	}
	snprintf(songs, sizeof(songs), "%d", lists[i - 1].songs);
	row->label = lists[i - 1].name;
	row->annotation = songs;
}

static const char* add(const char* list, const char* list_name, const char* path, const char* name, bool folder) {
	static char said[200];
	int added = 0;
	if (folder) {
		Queue queue = {0};
		if (Queue_ofFolder(&queue, path, NULL))
			added = Playlist_add(list, queue.songs, queue.count);
		Queue_free(&queue);
	} else {
		QueueSong song = {.format = AUDIO_FORMAT_UNKNOWN};
		snprintf(song.path, sizeof(song.path), "%s", path);
		snprintf(song.name, sizeof(song.name), "%s", name);
		added = Playlist_add(list, &song, 1);
	}
	if (added < 1)
		snprintf(said, sizeof(said), T("Already in %s"), list_name);
	else if (folder)
		snprintf(said, sizeof(said), TN(added, "%d song added to %s", "%d songs added to %s"), added, list_name);
	else
		snprintf(said, sizeof(said), T("Added to %s"), list_name);
	return said;
}

static const char* add_to_new(const char* path, const char* name, bool folder) {
	char list[512];
	const char* said = NULL;
	char* typed = Page_askName("Playlist name", NULL);
	if (typed && typed[0])
		said = !Playlist_isName(typed) ? N_("This name is not possible") : !Playlist_make(typed, list, sizeof(list)) ? N_("Already exists")
																													 : add(list, typed, path, name, folder);
	free(typed);
	return said;
}

static void show(SDL_Surface* screen, RowList* list, StatusSign sign, const char* path, const char* name, bool folder) {
	const Playlist* chosen = list->selected ? &lists[list->selected - 1] : NULL;
	UICoverPanel panel = {.title = chosen ? chosen->name : name};
	UIApp_beginPage(screen, "Add to Playlist", sign);
	list->font = font.medium;
	list->count = list_count + 1;
	list->get_row = get_row;
	list->list_id = lists;
	list->hint_pairs = (char*[]){"B", "CANCEL", "A", chosen ? "ADD" : "CREATE", NULL};
	list->max_width_override = UICoverPanel_listWidth(screen);
	(void)look_for_panel(screen, chosen ? chosen->path : path, !chosen && !folder, &panel);
	UICoverPanel_render(screen, &panel);
	UIApp_renderListView(list, screen);
	UIApp_presentFrame(screen);
}

const char* PlaylistChoice_run(SDL_Surface* screen, const char* path, const char* name, bool folder) {
	static RowList list;
	char where[512], what[256]; /* the caller's rows may change under it */
	StatusSign sign = STATUS_NONE;
	bool dirty = true;
	snprintf(where, sizeof(where), "%s", path);
	snprintf(what, sizeof(what), "%s", name ? name : "");
	list_count = Playlist_list(lists, PLAYLISTS_MOST);
	UIApp_resetListView(&list, list_count + 1, lists);
	while (1) {
		Keys_poll();
		const PageInput global = Page_input(screen, &sign, 0, NULL, 0, false);
		if (global.leave) /* the page before is told the same */
			return NULL;
		dirty |= global.dirty;
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}
		const RowListAction action = RowList_input(&list);
		if (action.type == ROWLIST_BACK)
			return NULL;
		if (action.type == ROWLIST_ACTIVATED)
			return action.index ? add(lists[action.index - 1].path, lists[action.index - 1].name, where, what, folder) : add_to_new(where, what, folder);
		Page_tend(&dirty, &sign);
		if (UIApp_pageTransitionNeedsRender() || Covers_poll())
			dirty = true;
		if ((dirty || RowList_isBusy(&list)) && !Dark_is()) {
			dirty = false;
			show(screen, &list, sign, where, what, folder);
		}
		Page_wait();
	}
}
