#include "module_settings.h"

#include <stdio.h>
#include <string.h>

#include "platform/platform.h"
#include "net_cover.h"
#include "ask.h"
#include "equalizer.h"
#include "equalizer_page.h"
#include "folder_page.h"
#include "lyrics.h"
#include "module_storage.h"
#include "phone_source.h"
#include "receive_page.h"
#include "settings.h"
#include "sleep_timer.h"
#include "spectrum.h"
#include "ui_app_theme.h"
#include "ui_settings.h"
#include "yt_dlp.h"
#include "ytdlp_updater.h"
#include "update_page.h"
#include "nxui/app/ui_action_sheet.h"
#include "nxui/app/ui_language.h"

/* Rows that are nothing but a setting */
static const struct {
	SettingsItem item;
	Setting setting;
} plain[] = {{SETTINGS_ITEM_SCREEN_OFF, SET_SCREEN_OFF}, {SETTINGS_ITEM_KEEP_PLAYING, SET_KEEP_PLAYING}, {SETTINGS_ITEM_PHONE, SET_PHONE}, {SETTINGS_ITEM_WIFI_RESTS, SET_WIFI_RESTS}, {SETTINGS_ITEM_POWER_MODE, SET_FAST}, {SETTINGS_ITEM_BASS_FILTER, SET_BASS_FILTER}, {SETTINGS_ITEM_SOFT_LIMITER, SET_LIMITER}, {SETTINGS_ITEM_SAMPLE_RATE, SET_SOURCE_RATE}, {SETTINGS_ITEM_LEVEL, SET_LEVEL}, {SETTINGS_ITEM_EARS, SET_EARS}, {SETTINGS_ITEM_JOIN, SET_JOIN}, {SETTINGS_ITEM_RESAMPLER, SET_RESAMPLER}, {SETTINGS_ITEM_BUFFER, SET_BUFFER}, {SETTINGS_ITEM_EFFECTS, SET_EFFECTS}, {SETTINGS_ITEM_APPEARANCE, SET_LIGHT}, {SETTINGS_ITEM_REDUCED_MOTION, SET_STILL}};

/* The port is asked about before it is switched: a charger in it meanwhile would be of no use. */
static void switch_port(SDL_Surface* screen) {
	const bool dac = !Settings_get(SET_PORT_DAC);
	if (dac && !Ask_sure(screen, "Use the bottom port for a DAC?", "Do not plug a charger into it meanwhile", N_("TURN ON")))
		return;
	Settings_set(SET_PORT_DAC, dac);
	System_port(dac);
}

/* The next value, or the one before. False: this row has none. */
static bool change(SDL_Surface* screen, SettingsItem item, int by) {
	for (size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); i++)
		if (plain[i].item == item) {
			Settings_step(plain[i].setting, by);
			if (item == SETTINGS_ITEM_PHONE)
				PhoneSource_follow();
			else if (item == SETTINGS_ITEM_POWER_MODE)
				Pace_setMost(Settings_get(SET_FAST));
			return true;
		}
	if (item == SETTINGS_ITEM_SLEEP_TIMER)
		SleepTimer_cycle(by, SDL_GetTicks());
	else if (item == SETTINGS_ITEM_LANGUAGE)
		UILanguage_step(by);
	else if (item == SETTINGS_ITEM_VISUALIZER_COLOR)
		Spectrum_setColor((Spectrum_getColor() + by + SPECTRUM_COLOR_COUNT) % SPECTRUM_COLOR_COUNT);
	else if (item == SETTINGS_ITEM_EQUALIZER)
		Equalizer_step(Equalizer_wayNow(), by);
	else if (item == SETTINGS_ITEM_USB_PORT)
		switch_port(screen);
	else
		return false;
	return true;
}

static PageEnd open_row(SDL_Surface* screen, SettingsItem item) {
	UIApp_clearHeaderTabs(); /* a page further in is none of these; show() has them again */
	if (item == SETTINGS_ITEM_RECEIVE)
		return ReceivePage_run(screen, MUSIC_FOLDER "/" RECEIVE_FOLDER, NULL);
	if (item == SETTINGS_ITEM_STORAGE)
		return StorageModule_run(screen);
	if (item == SETTINGS_ITEM_UPDATE)
		return UpdatePage_run(screen);
	if (item == SETTINGS_ITEM_EQUALIZER)
		return EqualizerPage_run(screen);
	if (item == SETTINGS_ITEM_CLEAR_CACHE && Ask_sure(screen, "Clear album art cache?", NULL, N_("CLEAR")))
		(Folder_empty(NET_COVERS_FOLDER), NetCover_drop());
	else if (item == SETTINGS_ITEM_CLEAR_LYRICS && Ask_sure(screen, "Clear lyrics cache?", NULL, N_("CLEAR")))
		Folder_empty(LYRICS_FOLDER);
	else if (item == SETTINGS_ITEM_YTDLP_UPDATE && Page_goOnline(screen) && (YTDLP_isAvailable() ? Ask_sure(screen, "Update yt-dlp?", NULL, N_("UPDATE")) : Ask_sure(screen, "Fetch yt-dlp?", "It takes 40 MB on the card", N_("DOWNLOAD"))))
		(void)YtdlpUpdater_start(); /* the page says how it goes until it is done */
	UISettings_refreshCacheSizes();
	return PAGE_BACK;
}

static void show(SDL_Surface* screen, StatusSign sign, SettingsPage page, int row) {
	UIApp_setHeaderTabs(UISettings_pages, SETTINGS_PAGES, page);
	render_settings_menu(screen, sign, page, row);
	if (YtdlpUpdater_isRunning()) {
		const char* says = YtdlpUpdater_getStatus()->message;
		UIDialog_showBusy(screen, YTDLP_isAvailable() ? "Updating yt-dlp..." : "Fetching yt-dlp...", says[0] ? says : "Please wait", false);
	}
	UIApp_presentFrame(screen);
}

/* The program that is brought up to date has said something else, or is done. */
static bool update_moved(void) {
	static char said[128];
	static bool ran;
	const bool runs = YtdlpUpdater_isRunning(), moved = runs != ran || (runs && strcmp(said, YtdlpUpdater_getStatus()->message) != 0);
	ran = runs;
	if (moved)
		snprintf(said, sizeof(said), "%s", YtdlpUpdater_getStatus()->message);
	return moved;
}

static PageEnd run(SDL_Surface* screen) {
	StatusSign sign = STATUS_NONE;
	SettingsPage page = SETTINGS_PLAYBACK;
	int rows[SETTINGS_PAGES] = {0}; /* each page keeps its place */
	bool dirty = true;
	YtdlpUpdater_init();
	UISettings_refreshCacheSizes();
	Equalizer_look();
	while (1) {
		Keys_poll();
		MenuItem items[1];
		int count = 0;
		Page_addChoice(items, &count, "Quit App", CHOICE_QUIT);
		const PageInput global = Page_input(screen, &sign, 0, items, count, false);
		if (global.leave)
			return PAGE_QUIT;
		dirty |= global.dirty;
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}
		if (!YtdlpUpdater_isRunning()) {
			int* row = &rows[page];
			const SettingsItem item = UISettings_itemOfRow(page, *row);
			const int step = Page_tabStep();
			const int by = Keys_wentDown(KEYS_LEFT) ? -1 : Keys_wentDown(KEYS_RIGHT | KEYS_A) ? 1
																							  : 0;
			if (Keys_wentDown(KEYS_B))
				return PAGE_BACK;
			if (step) {
				page = (SettingsPage)((page + SETTINGS_PAGES + step) % SETTINGS_PAGES);
				dirty = true;
			} else if (Keys_walk(row, UISettings_rows(page)))
				dirty = true;
			else if (by) {
				/* the equalizer has both: a quick change here, and a page of its own */
				const bool opens = item == SETTINGS_ITEM_EQUALIZER && Keys_wentDown(KEYS_A);
				if ((opens || !change(screen, item, by)) && Keys_wentDown(KEYS_A) && open_row(screen, item) == PAGE_QUIT)
					return PAGE_QUIT;
				dirty = true;
			}
		}
		Page_tend(&dirty, &sign);
		dirty |= UISettings_pollCacheSizes();
		dirty |= UISettings_changed();
		dirty |= update_moved();
		if ((dirty || UIApp_pageTransitionNeedsRender()) && !Dark_is()) {
			dirty = false;
			show(screen, sign, page, rows[page]);
		}
		Page_wait();
	}
}

PageEnd SettingsModule_run(SDL_Surface* screen) {
	const PageEnd reason = run(screen);
	UIApp_clearHeaderTabs();
	return reason;
}
