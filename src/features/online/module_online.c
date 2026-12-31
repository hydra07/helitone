#include "module_online.h"

#include <stdio.h>
#include <string.h>

#include "platform/platform.h"
#include "downloader.h"
#include "local_play.h"
#include "module_search.h"
#include "online.h"
#include "online_rows.h"
#include "song_page.h"
#include "thumbs.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_media_rows.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_tokens.h"

typedef enum { PAGE_RECENT,
			   PAGE_QUEUE } Page;
enum { CTX_QUEUE = 1,
	   CTX_FORGET };

static struct {
	Page page;
	bool dirty;
	StatusSign show_setting;
	int recent, recent_first;
	int queued, queue_first;
	char toast[128];
	uint32_t toast_since;
} at;

static const OnlineItem* recent;
static int recent_count;
/* What is on its way to the card, taken once a frame: it goes on meanwhile. */
static DownloaderItem queue[DOWNLOADER_MAX_QUEUE];
static int queue_count;

static void say(const char* text) {
	snprintf(at.toast, sizeof(at.toast), "%s", text);
	at.toast_since = SDL_GetTicks();
	at.dirty = true;
}

static void look(void) {
	recent_count = Online_recent(&recent);
	if (at.recent >= recent_count)
		at.recent = recent_count > 0 ? recent_count - 1 : 0;
	const DownloaderItem* now = Downloader_getQueue(&queue_count);
	memcpy(queue, now, sizeof(queue[0]) * (size_t)queue_count);
	if (at.queued >= queue_count)
		at.queued = queue_count > 0 ? queue_count - 1 : 0;
}

/* ------------------------------------------------------------- what is shown */

static void recent_row(void* unused, int i, UIMediaRow* row) {
	(void)unused;
	OnlineRows_row(&recent[i], row);
}

static void queue_row(void* unused, int i, UIMediaRow* row) {
	static char text[64];
	char file[96], url[96];
	const DownloaderItem* item = &queue[i];
	(void)unused;
	Online_pictureOf(item->video_id, file, sizeof(file), url, sizeof(url));
	row->title = item->title;
	row->pictures = true;
	row->picture = Thumbs_look(file, url, UIApp_mediaPictureSide(), UI_RADIUS_THUMB);
	row->has_progress = item->state == DOWNLOADER_DOWNLOADING;
	row->progress = (float)item->progress_percent / 100.0f;
	if (row->has_progress)
		snprintf(text, sizeof(text), "%d%%", item->progress_percent);
	else
		snprintf(text, sizeof(text), "%s", item->state == DOWNLOADER_FAILED ? T("Failed") : T("Waiting"));
	row->text = text;
}

static void render_queue(SDL_Surface* screen) {
	if (queue_count == 0) {
		UIKit_renderEmptyPage(screen, UI_GLYPH_DOWNLOAD, "Nothing is downloading", "Finished songs are in the library", (char*[]){"B", "BACK", NULL});
		return;
	}
	char** hints = queue[at.queued].state == DOWNLOADER_FAILED ? (char*[]){"B", "BACK", "X", "REMOVE", "A", "TRY AGAIN", NULL} : queue[at.queued].state == DOWNLOADER_DOWNLOADING ? (char*[]){"B", "BACK", "X", "CANCEL", NULL}
																															 : !Downloader_isRunning()							  ? (char*[]){"B", "BACK", "X", "REMOVE", "A", "DOWNLOAD", NULL}
																																												  : (char*[]){"B", "BACK", "X", "REMOVE", NULL};
	const UIMediaList list = {.id = queue, .count = queue_count, .selected = at.queued, .first = &at.queue_first, .row = queue_row, .hints = hints};
	UIApp_renderMediaList(screen, &list);
}

static void render(SDL_Surface* screen) {
	UIApp_beginPage(screen, at.page == PAGE_QUEUE ? N_("Downloads") : N_("Online"), at.show_setting);
	UIKit_renderToast(screen, at.toast, at.toast_since);
	if (at.page == PAGE_QUEUE) {
		render_queue(screen);
	} else if (recent_count) {
		const UIMediaList list = {.id = &at.recent, .count = recent_count, .selected = at.recent, .first = &at.recent_first, .row = recent_row, .hints = OnlineRows_hints(recent[at.recent].path, "SEARCH")};
		UIApp_renderMediaList(screen, &list);
	} else
		UIKit_renderEmptyPage(screen, UI_GLYPH_SONG, "Any song, without downloading it", "What you listen to from the net stays here",
							  (char*[]){"B", "BACK", "Y", "SEARCH", NULL});
}

/* ------------------------------------------------------------- the buttons */

static PageEnd play(SDL_Surface* screen, const OnlineItem* item) {
	const UIAppTabs before = UIApp_headerTabs();
	const OnlineItem now = *item; /* it moves to the first place */
	Online_played(&now);
	at.recent = at.recent_first = 0;
	const PageEnd reason = LocalPlay_online(now.path, 0) ? SongPage_run(screen) : PAGE_BACK;
	UIApp_setHeaderTabs(before.labels, before.count, before.active);
	const char* failed = LocalPlay_takeFailure();
	if (failed)
		say(failed);
	at.dirty = true;
	return reason;
}

static void queue_input(void) {
	if (UIApp_navigateRows(&at.queued, queue_count))
		at.dirty = true;
	else if (queue_count > 0 && Keys_wentDown(KEYS_A))
		at.dirty |= Downloader_queueRetry(queue[at.queued].video_id);
	else if (queue_count > 0 && Keys_wentDown(KEYS_X))
		at.dirty |= Downloader_queueRemoveId(queue[at.queued].video_id);
	else if (Keys_wentDown(KEYS_B)) {
		at.page = PAGE_RECENT;
		at.dirty = true;
	}
}

PageEnd OnlineModule_run(SDL_Surface* screen) {
	(void)Downloader_init();
	Thumbs_retry();
	at.show_setting = STATUS_NONE;
	at.toast[0] = '\0';
	at.page = PAGE_RECENT;
	at.dirty = true;

	while (1) {
		Keys_poll();
		look();
		const OnlineItem* item = at.page == PAGE_RECENT && recent_count ? &recent[at.recent] : NULL;
		MenuItem items[8];
		int count = 0;
		char line[64];
		if (item)
			OnlineRows_menu(item->path, items, &count, 4);
		if (at.page == PAGE_RECENT && queue_count) {
			snprintf(line, sizeof(line), T("Downloads (%d)"), queue_count);
			Page_addChoice(items, &count, line, CTX_QUEUE);
		}
		if (item)
			Page_addChoice(items, &count, "Forget These Songs", CTX_FORGET);
		Page_addChoice(items, &count, "Quit App", CHOICE_QUIT);
		const PageInput global = Page_input(screen, &at.show_setting, 0, items, count, false);
		at.dirty |= global.dirty;
		if (global.leave)
			return PAGE_QUIT;
		const char* news = NULL;
		if (global.chosen == CTX_QUEUE || global.chosen == CTX_FORGET || (item && OnlineRows_chosen(screen, item->path, global.chosen, &news))) {
			if (global.chosen == CTX_QUEUE)
				at.page = PAGE_QUEUE;
			else if (global.chosen == CTX_FORGET)
				Online_forgetRecent();
			if (news)
				say(news);
			at.dirty = true;
			continue;
		}
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}

		if (at.page == PAGE_QUEUE) {
			queue_input();
		} else {
			const int step = Page_tabStep();
			if (step) {
				Online_keepRecent();
				return step < 0 ? PAGE_TAB_LEFT : PAGE_TAB_RIGHT;
			}
			if (UIApp_navigateRows(&at.recent, recent_count)) {
				at.dirty = true;
			} else if (Keys_wentDown(KEYS_B)) {
				Online_keepRecent();
				return PAGE_BACK;
			} else if (Keys_wentDown(KEYS_Y)) {
				if (SearchModule_run(screen, SEARCH_ONLINE) == PAGE_QUIT)
					return PAGE_QUIT;
				at.recent = at.recent_first = 0;
				at.dirty = true;
			} else if (item && Keys_wentDown(KEYS_X)) {
				if ((news = OnlineRows_keep(item->path)))
					say(news);
				at.dirty = true;
			} else if (item && Keys_wentDown(KEYS_A)) {
				if (play(screen, item) == PAGE_QUIT)
					return PAGE_QUIT;
			}
		}

		if (OnlineRows_poll() || Thumbs_poll() || UIApp_pageTransitionNeedsRender())
			at.dirty = true;
		Page_tend(&at.dirty, &at.show_setting);
		Page_tickToast(at.toast, at.toast_since, &at.dirty);
		if (at.dirty && !Dark_is()) {
			at.dirty = false;
			look();
			render(screen);
			UIApp_presentFrame(screen);
		}
		Page_wait();
	}
}
