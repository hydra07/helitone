#include "online_rows.h"

#include <stdio.h>
#include <string.h>

#include "playlist_choice.h"
#include "platform/platform.h"
#include "downloader.h"
#include "page.h"
#include "local_play.h"
#include "playback/playback_service.h"
#include "online_song.h"
#include "thumbs.h"
#include "ui_utils.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_tokens.h"

enum { CTX_KEEP = ONLINE_CTX_FIRST,
	   CTX_NEXT,
	   CTX_LIST };

static const DownloaderItem* on_its_way(const char* id) {
	int count = 0;
	const DownloaderItem* queue = Downloader_getQueue(&count);
	for (int i = 0; i < count; i++)
		if (strcmp(queue[i].video_id, id) == 0)
			return &queue[i];
	return NULL;
}

void OnlineRows_row(const OnlineItem* item, UIMediaRow* row) {
	static char text[256];
	char id[ONLINE_SONG_ID], length[16] = "", file[96], url[96];
	const int size = UIApp_mediaPictureSide();
	if (!OnlineSong_id(item->path, id))
		return;
	Online_picture(item->path, file, sizeof(file), url, sizeof(url));
	row->title = item->title;
	row->pictures = true;
	row->picture = Thumbs_look(file, url, size, UI_RADIUS_THUMB);
	const DownloaderItem* coming = on_its_way(id);
	if (coming && coming->state == DOWNLOADER_DOWNLOADING) {
		snprintf(text, sizeof(text), "%d%%", coming->progress_percent);
		row->has_progress = true;
		row->progress = (float)coming->progress_percent / 100.0f;
	} else {
		if (item->seconds > 0)
			Small_time(length, sizeof(length), item->seconds);
		snprintf(text, sizeof(text), "%s%s%s", item->singer, item->singer[0] && length[0] ? UIKit_META_SEP : "", length);
		row->chip = coming ? (coming->state == DOWNLOADER_FAILED ? "FAILED" : "WAITING") : Downloader_fileOf(id, NULL, 0) ? "SAVED"
																														  : NULL;
	}
	row->text = text;
}

char** OnlineRows_hints(const char* path, char* search) {
	static char* hints[9];
	char id[ONLINE_SONG_ID];
	int count = 0;
	const DownloaderItem* coming = OnlineSong_id(path, id) ? on_its_way(id) : NULL;
	hints[count++] = "B", hints[count++] = "BACK";
	if (coming || !Downloader_fileOf(id, NULL, 0))
		hints[count++] = "X", hints[count++] = !coming ? N_("DOWNLOAD") : coming->state == DOWNLOADER_FAILED ? N_("TRY AGAIN")
																											 : N_("CANCEL");
	hints[count++] = "Y", hints[count++] = search;
	hints[count++] = "A", hints[count++] = "PLAY";
	hints[count] = NULL;
	return hints;
}

const char* OnlineRows_keep(const char* path) {
	char id[ONLINE_SONG_ID], name[DOWNLOADER_TITLE_LEN];
	if (!OnlineSong_id(path, id))
		return NULL;
	const DownloaderItem* coming = on_its_way(id);
	if (coming && coming->state == DOWNLOADER_FAILED) {
		(void)Downloader_queueRetry(id);
		return NULL;
	}
	if (coming) {
		(void)Downloader_queueRemoveId(id);
		return NULL;
	}
	if (Downloader_fileOf(id, NULL, 0))
		return N_("It is in the library, under Downloaded");
	if (!Downloader_canKeep(id))
		return N_("yt-dlp is missing");
	OnlineSong_fileName(path, name, sizeof(name));
	return Downloader_queueAdd(id, name) >= 0 ? N_("It is downloading; the music may go on") : N_("The queue is full");
}

bool OnlineRows_poll(void) {
	static uint32_t last;
	int count = 0;
	const DownloaderItem* queue = Downloader_getQueue(&count);
	uint32_t now = 2166136261u ^ (uint32_t)Downloader_countOnCard();
	for (const uint8_t *b = (const uint8_t*)queue, *end = (const uint8_t*)(queue + count); b < end; b++)
		now = (now ^ *b) * 16777619u;
	const bool changed = now != last;
	last = now;
	return changed;
}

void OnlineRows_menu(const char* path, MenuItem* items, int* count, int most) {
	char id[ONLINE_SONG_ID];
	PlaybackSnapshot now;
	if (!OnlineSong_id(path, id))
		return;
	if (LocalPlay_hasQueue() && PlaybackService_readSnapshot(PlaybackService_global(), &now) && strcmp(now.uri, path) != 0)
		Page_addChoiceOf(items, count, most, "Play Next", CTX_NEXT);
	if (!Downloader_fileOf(id, NULL, 0) && Downloader_canKeep(id))
		Page_addChoiceOf(items, count, most, on_its_way(id) ? "Cancel the Download" : "Download", CTX_KEEP);
	Page_addChoiceOf(items, count, most, "Add to Playlist", CTX_LIST);
}

bool OnlineRows_chosen(SDL_Surface* screen, const char* path, int context_id, const char** say) {
	char id[ONLINE_SONG_ID], name[DOWNLOADER_TITLE_LEN];
	*say = NULL;
	if (context_id < CTX_KEEP || context_id > CTX_LIST || !OnlineSong_id(path, id))
		return false;
	OnlineSong_names(path, name, sizeof(name), NULL, 0);
	switch (context_id) {
	case CTX_KEEP:
		*say = OnlineRows_keep(path);
		break;
	case CTX_NEXT:
		*say = LocalPlay_addNext(path, name) ? N_("It comes after this song") : NULL;
		break;
	case CTX_LIST:
		*say = PlaylistChoice_run(screen, path, name, false);
		break;
	}
	return true;
}
