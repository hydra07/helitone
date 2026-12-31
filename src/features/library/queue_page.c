#include "queue_page.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "covers.h"
#include "local_play.h"
#include "music_icons.h"
#include "online.h"
#include "online_song.h"
#include "thumbs.h"
#include "ui_utils.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_media_rows.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_tokens.h"

static struct {
	QueueSong* tracks;
	int count, current;
	unsigned stamp;
} queue;

static void take(void) {
	const unsigned now = LocalPlay_stamp();
	if (queue.tracks && now != queue.stamp) {
		queue.count = LocalPlay_queue(queue.tracks, QUEUE_MOST, &queue.current);
		queue.stamp = now;
	}
}

static void show_row(void* unused, int i, UIMediaRow* row) {
	static char name[256], about[256];
	char id[ONLINE_SONG_ID], file[96], url[96];
	const char* path = queue.tracks[i].path;
	const int size = UIApp_mediaPictureSide(), radius = UI_RADIUS_THUMB;
	(void)unused;
	row->pictures = true;
	about[0] = '\0';
	if (OnlineSong_id(path, id)) {
		OnlineSong_names(path, name, sizeof(name), about, sizeof(about));
		Online_picture(id, file, sizeof(file), url, sizeof(url));
		row->picture = Thumbs_look(file, url, size, radius);
	} else {
		const CoverInfo* cover = Covers_look(path, size, radius);
		row->picture = cover ? cover->image : NULL;
		row->icon = cover && !cover->image ? Icon_get(ICON_SONG, UIKit_palette()->light) : NULL;
		if (cover)
			snprintf(about, sizeof(about), "%s", cover->artist);
		name_of_song(path, name, sizeof(name));
	}
	row->title = name;
	row->text = about;
	row->chip = i == queue.current ? "NOW PLAYING" : NULL;
	row->done = i < queue.current;
}

PageEnd QueuePage_run(SDL_Surface* screen) {
	StatusSign show_setting = STATUS_NONE;
	PageEnd reason = PAGE_BACK;
	int first = 0;
	bool dirty = true;
	queue.tracks = malloc(sizeof(*queue.tracks) * QUEUE_MOST);
	queue.stamp = ~LocalPlay_stamp();
	queue.count = 0;
	take();
	int selected = queue.current;
	first = selected;
	while (queue.tracks) {
		Keys_poll();
		const PageInput global = Page_input(screen, &show_setting, 0, NULL, 0, false);
		dirty |= global.dirty;
		if (global.leave) {
			reason = PAGE_QUIT;
			break;
		}
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}
		const unsigned before = queue.stamp;
		const bool followed = selected == queue.current;
		take();
		if (queue.stamp != before) {
			if (followed)
				selected = queue.current;
			dirty = true;
		}
		if (selected >= queue.count)
			selected = queue.count > 0 ? queue.count - 1 : 0;
		if (UIApp_navigateRows(&selected, queue.count))
			dirty = true;
		else if (Keys_wentDown(KEYS_B))
			break;
		else if (queue.count && Keys_wentDown(KEYS_A)) {
			if (selected != queue.current)
				(void)LocalPlay_playAt(selected);
			break;
		} else if (queue.count && Keys_wentDown(KEYS_X)) {
			LocalPlay_removeAt(selected);
			dirty = true;
		}
		Page_tend(&dirty, &show_setting);
		if (Thumbs_poll() || UIApp_pageTransitionNeedsRender())
			dirty = true;
		if (dirty && !Dark_is()) {
			dirty = false;
			UIApp_beginPage(screen, N_("Up Next"), show_setting);
			const UIMediaList list = {.id = &queue, .count = queue.count, .selected = selected, .first = &first, .row = show_row, .hints = selected == queue.current ? (char*[]){"B", "BACK", NULL} : (char*[]){"B", "BACK", "X", "REMOVE", "A", "PLAY", NULL}};
			if (queue.count)
				UIApp_renderMediaList(screen, &list);
			else
				UIKit_renderEmptyState(screen, "Nothing comes after this song", NULL, NULL);
			UIApp_presentFrame(screen);
		}
		Page_wait();
	}
	free(queue.tracks);
	queue.tracks = NULL;
	return reason;
}
