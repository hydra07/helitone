#include "module_radio.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "platform/platform.h"
#include "net_cover.h"
#include "player.h"
#include "radio.h"
#include "station_lists.h"
#include "spectrum.h"
#include "ui_app_theme.h"
#include "over_page.h"
#include "ui_player.h"
#include "ui_radio.h"
#include "playback/playback_service.h"
#include "nxui/app/ui_action_sheet.h"
#include "nxui/app/ui_effects.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_media_rows.h"
#include "nxui/app/ui_player_layers.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_sprites.h"
#include "nxui/app/ui_language.h"

typedef enum { PAGE_LIST,
			   PAGE_PLAYING,
			   PAGE_COUNTRIES,
			   PAGE_STATIONS,
			   PAGE_HELP } RadioPage;

// The page's own context-menu items
enum { MENU_ADD = 1,
	   MENU_DELETE,
	   MENU_HELP,
	   MENU_REFRESH };

/* Flicking through the stations opens one connection, for the one the user stops at. */
#define TUNE_AFTER_MS 600u

static struct {
	RadioPage page, help_from;
	bool dirty, screen_off;
	StatusSign show_setting;
	int station, station_first; /* in the user's list; what the player page shows too */
	bool tuning;				/* that station does not play yet */
	uint32_t tuning_since;
	char country[8];
	int found, found_first; /* in the stations of a country */
	int help_first;
	char toast[160];
	uint32_t toast_since;
} at;

/* The question whether to remove a station. */
static struct {
	bool open;
	char name[128], url[512];
} remove_station;

static void say(const char* text) {
	snprintf(at.toast, sizeof(at.toast), "%s", text);
	at.toast_since = SDL_GetTicks();
	at.dirty = true;
}

static void go(RadioPage page) {
	at.page = page;
	at.dirty = true;
}

/* ------------------------------------------------------------- what plays */

static bool is_active(void) {
	PlaybackSnapshot playing;
	return PlaybackService_readSnapshot(PlaybackService_global(), &playing) &&
		   playing.source == PLAYBACK_SOURCE_RADIO && playing.state != PLAYBACK_STATE_STOPPED &&
		   playing.state != PLAYBACK_STATE_ERROR && playing.state != PLAYBACK_STATE_PAUSED;
}

static bool play(const char* url) {
	return url && url[0] && Radio_play(url);
}

static void tune_now(void) {
	const Station* stations;
	if (at.tuning && at.station >= 0 && at.station < OwnStations_all(&stations))
		(void)play(stations[at.station].url);
	at.tuning = false;
	at.dirty = true;
}

static void step_station(int step) {
	const Station* stations;
	const int count = OwnStations_all(&stations);
	if (count < 2)
		return;
	at.station = ((at.station < 0 ? 0 : at.station) + step + count) % count;
	at.tuning = true;
	at.tuning_since = SDL_GetTicks();
	PlayerUI_pressed(step > 0 ? PLAYER_BUTTON_NEXT : PLAYER_BUTTON_PREVIOUS);
	at.dirty = true;
}

/* Nothing of the player page stays behind, on the screen or in memory. */
static void drop_player_page(void) {
	UIPlayerLayers_releaseAll();
	PlayerUI_reset();
	Spectrum_quitNoPresent();
}

static void open_player_page(void) {
	const int index = OwnStations_find(Radio_url());
	PlayerUI_reset();
	Spectrum_init();
	if (index >= 0 || at.page != PAGE_LIST)
		at.station = index;
	at.tuning = false;
	Dark_touched();
	go(PAGE_PLAYING);
}

// The buttons of a headset, while nothing else is listened to
static void handle_presseds(void) {
	MediaKey event;
	while ((event = Keys_media()) != MEDIA_NONE) {
		if (event == MEDIA_PLAY)
			(void)Playing_toggle();
		else if (event == MEDIA_NEXT || event == MEDIA_PREVIOUS)
			(void)Playing_skip(event == MEDIA_NEXT ? 1 : -1);
	}
}

/* ------------------------------------------------------------- waiting for the network */

/* Lists of stations take up to some seconds, so they are fetched on a thread, and B gives
 * up on them at any moment. */
typedef struct {
	enum { GET_COUNTRIES,
		   GET_STATIONS } what;
	char country[8]; /* GET_STATIONS */
	bool force;
	volatile bool stop;
	bool found, answered;
	int holders; /* the page and the thread: the last one frees it */
} Request;
static Request* waiting;

static void leave_request(Request* r) {
	if (__atomic_sub_fetch(&r->holders, 1, __ATOMIC_ACQ_REL) == 0)
		free(r);
}

static void* run_request(void* arg) {
	Request* r = arg;
	switch (r->what) {
	case GET_COUNTRIES:
		r->found = WorldStations_fetch(NULL, r->force, &r->stop);
		break;
	case GET_STATIONS:
		r->found = WorldStations_fetch(r->country, r->force, &r->stop);
		break;
	}
	__atomic_store_n(&r->answered, true, __ATOMIC_RELEASE);
	leave_request(r);
	return NULL;
}

static void ask(const Request* what) {
	pthread_t thread;
	waiting = calloc(1, sizeof(*waiting));
	if (!waiting)
		return;
	*waiting = *what;
	waiting->holders = 2;
	if (pthread_create(&thread, NULL, run_request, waiting) == 0) {
		pthread_detach(thread);
	} else {
		waiting->holders = 1;
		waiting->answered = true;
	}
	at.dirty = true;
}

static void give_up(void) {
	if (waiting) {
		waiting->stop = true;
		leave_request(waiting);
	}
	waiting = NULL;
	at.dirty = true;
}

/* The page comes at once and says how the connection goes. */
static void open_station(SDL_Surface* screen, int index) {
	const Station* stations;
	if (index < 0 || index >= OwnStations_all(&stations))
		return;
	if (is_active() && strcmp(stations[index].url, Radio_url()) == 0) {
		open_player_page(); /* it plays already */
		return;
	}
	if (!Page_goOnline(screen)) {
		at.dirty = true; /* it has said why */
		return;
	}
	at.dirty = true;
	PlaybackService_stopActive(PlaybackService_global());
	if (play(stations[index].url))
		open_player_page();
	else
		say("This station cannot be played");
}

static void show_countries(void) {
	static bool said_where_from;
	const StationCountry* countries;
	const int count = WorldStations_countries(&countries);
	UIApp_resetListView(RadioUI_countryRows(), count, countries);
	if (count > 0 && !said_where_from) {
		say("The stations are from radio-browser.info");
		said_where_from = true;
	}
	go(PAGE_COUNTRIES);
}

static void show_country(void) {
	at.found = at.found_first = 0;
	go(PAGE_STATIONS);
}

/* What was fetched once is on the card and there at once, without a network too. */
static void find_countries(SDL_Surface* screen, bool force) {
	if (!force && WorldStations_isHere(NULL))
		show_countries();
	else if (Page_goOnline(screen))
		ask(&(Request){.what = GET_COUNTRIES, .force = force});
	else
		at.dirty = true;
}

static void find_stations(SDL_Surface* screen, bool force) {
	if (!force && WorldStations_isHere(at.country)) {
		show_country();
		return;
	}
	if (Page_goOnline(screen)) {
		Request r = {.what = GET_STATIONS, .force = force};
		snprintf(r.country, sizeof(r.country), "%s", at.country);
		ask(&r);
	}
	at.dirty = true;
}

static void take_answer(void) {
	Request done = *waiting;
	leave_request(waiting);
	waiting = NULL;
	at.dirty = true;
	if (!done.found) {
		say("Nothing came back: check the Wi-Fi");
	} else if (done.what == GET_COUNTRIES) {
		show_countries();
	} else {
		show_country();
	}
}

/* ------------------------------------------------------------- the dark screen */

static void wait_turn(void) {
	if (Dark_is())
		Dark_wait();
	else
		Page_wait();
}

/* True while the screen is off, or says that it is about to be. */
static bool stay_dark(SDL_Surface* screen) {
	if (Dark_isAnnounced()) {
		if (Dark_isDue()) {
			at.screen_off = true;
			drop_player_page();
			Screen_clear();
			UIApp_presentFrame(screen);
			Dark_begin();
		} else if (at.dirty) {
			drop_player_page();
			Screen_clear();
			Over_goesDark(screen);
			UIApp_presentFrame(screen);
			at.dirty = false;
		}
		wait_turn();
		return true;
	}
	if (!at.screen_off)
		return false;
	if (Dark_wakePressed()) {
		at.screen_off = false;
		Dark_end();
		Dark_touched();
		Spectrum_init();
		at.dirty = true;
		return true;
	}
	handle_presseds();
	wait_turn();
	return true;
}

/* ------------------------------------------------------------- the buttons */

static void remove_it(void) {
	const int before = at.station;
	const Station* stations;
	(void)OwnStations_remove(remove_station.url);
	const int count = OwnStations_all(&stations);
	at.station = before < count ? before : count > 0 ? count - 1
													 : 0;
	char text[200];
	snprintf(text, sizeof(text), T("Removed: %s"), remove_station.name);
	say(text);
}

static void ask_to_remove(const char* name, const char* url) {
	remove_station.open = true;
	snprintf(remove_station.name, sizeof(remove_station.name), "%s", name);
	snprintf(remove_station.url, sizeof(remove_station.url), "%s", url);
	at.dirty = true;
}

/* The stations of the country in the order of their names. */
static int order[256], ordered;

static const Station* sorting;
static int by_name(const void* a, const void* b) {
	return strcasecmp(sorting[*(const int*)a].name, sorting[*(const int*)b].name);
}

static void put_in_order(void) {
	const int count = WorldStations_of(at.country, &sorting);
	ordered = count < (int)(sizeof(order) / sizeof(order[0])) ? count : (int)(sizeof(order) / sizeof(order[0]));
	for (int i = 0; i < ordered; i++)
		order[i] = i;
	qsort(order, (size_t)ordered, sizeof(order[0]), by_name);
}

// False: back to Home
static bool list_input(SDL_Surface* screen) {
	const Station* stations;
	const int count = OwnStations_all(&stations);
	at.station = at.station < 0 ? 0 : at.station < count ? at.station
								  : count > 0			 ? count - 1
														 : 0;
	if (UIApp_navigateRows(&at.station, count)) {
		at.dirty = true;
	} else if (Keys_wentDown(KEYS_A) && count > 0) {
		open_station(screen, at.station);
	} else if (Keys_wentDown(KEYS_Y)) {
		find_countries(screen, false);
	} else if (Keys_wentDown(KEYS_X) && is_active()) {
		open_player_page();
	} else if (Keys_wentDown(KEYS_B)) {
		if (!is_active())
			Radio_free();
		return false;
	}
	return true;
}

static void playing_input(void) {
	const bool active = is_active();
	Awake_forPlaying(active);
	if (Keys_anyDown())
		Dark_touched();
	if (at.tuning && SDL_GetTicks() - at.tuning_since >= TUNE_AFTER_MS)
		tune_now();
	if (!at.tuning) { /* a headset may have changed it */
		const int index = OwnStations_find(Radio_url());
		at.dirty |= index != at.station;
		at.station = index;
	}

	if (Keys_wentDown(KEYS_UP) || Keys_wentDown(KEYS_R1)) {
		step_station(1);
	} else if (Keys_wentDown(KEYS_DOWN) || Keys_wentDown(KEYS_L1)) {
		step_station(-1);
	} else if (Keys_wentDown(KEYS_A)) {
		PlayerUI_pressed(PLAYER_BUTTON_PLAY);
		if (at.tuning)
			tune_now();
		else if (active)
			Radio_stop();
		else
			(void)play(Radio_url());
		at.dirty = true;
	} else if (Keys_wentDown(KEYS_L2) || Keys_wentDown(KEYS_FN1)) {
		PlayerUI_nextVisualizer();
		at.dirty = true;
	} else if (Keys_wentDown(KEYS_B)) {
		tune_now();
		drop_player_page();
		Awake_forPlaying(is_active());
		go(PAGE_LIST);
		return;
	} else if (Keys_tapped(KEYS_SELECT, SDL_GetTicks())) {
		Dark_announce();
		at.dirty = true;
	}
	if (active && Dark_comes())
		at.dirty = true;
	if (NetCover_poll() || RadioUI_changed() || PlayerUI_captureVisualSnapshot())
		at.dirty = true;
}

static void countries_input(SDL_Surface* screen) {
	RowList* v = RadioUI_countryRows();
	const RowListAction act = RowList_input(v);
	if (act.type == ROWLIST_ACTIVATED) {
		const StationCountry* countries;
		(void)WorldStations_countries(&countries);
		snprintf(at.country, sizeof(at.country), "%s", countries[act.index].code);
		find_stations(screen, false);
	} else if (act.type == ROWLIST_BUTTON && act.btn == KEYS_A) {
		find_countries(screen, true);
	} else if (act.type == ROWLIST_BACK) {
		go(PAGE_LIST);
	} else if (Keys_repeats(KEYS_R1) || Keys_repeats(KEYS_L1)) {
		(void)RowList_jumpLetter(v, Keys_repeats(KEYS_R1) ? 1 : -1);
	}
	at.dirty |= RowList_isBusy(v);
}

static void stations_input(void) {
	const Station* stations;
	(void)WorldStations_of(at.country, &stations);
	if (UIApp_navigateRows(&at.found, ordered)) {
		at.dirty = true;
	} else if (Keys_wentDown(KEYS_A) && at.found < ordered) {
		const Station* s = &stations[order[at.found]];
		char text[200];
		if (OwnStations_find(s->url) >= 0) {
			ask_to_remove(s->name, s->url);
		} else if (OwnStations_add(s)) {
			snprintf(text, sizeof(text), T("Added: %s"), s->name);
			say(text);
		} else {
			snprintf(text, sizeof(text), T("There is room for %d stations"), OWN_STATIONS_MOST);
			say(text);
		}
	} else if (Keys_wentDown(KEYS_B)) {
		go(PAGE_COUNTRIES);
	}
}

static void help_input(void) {
	const int step = Keys_repeats(KEYS_DOWN) ? 1 : Keys_repeats(KEYS_UP) ? -1
																		 : 0;
	if (step) {
		at.help_first += step;
		at.dirty = true;
	} else if (Keys_wentDown(KEYS_B)) {
		go(at.help_from);
	}
}

/* ------------------------------------------------------------- the page */

static void render(SDL_Surface* screen) {
	if (waiting) {
		RadioUI_waiting(screen, at.show_setting, waiting->what == GET_STATIONS);
		return;
	}
	switch (at.page) {
	case PAGE_LIST:
		RadioUI_stations(screen, at.show_setting, at.station, &at.station_first);
		UIKit_renderToast(screen, at.toast, at.toast_since);
		break;
	case PAGE_PLAYING:
		RadioUI_onAir(screen, at.show_setting, at.station);
		(void)PlayerUI_tick(); /* what moves belongs to this frame too */
		break;
	case PAGE_COUNTRIES:
		RadioUI_countries(screen, at.show_setting);
		UIKit_renderToast(screen, at.toast, at.toast_since);
		break;
	case PAGE_STATIONS:
		put_in_order();
		RadioUI_country(screen, at.show_setting, at.country, order, ordered, at.found, &at.found_first);
		UIKit_renderToast(screen, at.toast, at.toast_since);
		break;
	case PAGE_HELP:
		RadioUI_help(screen, at.show_setting, &at.help_first);
		break;
	}
	if (remove_station.open)
		UIDialog_ask(screen, "Remove this station?", remove_station.name, N_("REMOVE"));
}

static int menu_items(MenuItem* items, int size) {
	const Station* stations;
	int count = 0;
	if (at.page == PAGE_LIST) {
		Page_addChoiceOf(items, &count, size, "Add Stations", MENU_ADD);
		if (at.station >= 0 && at.station < OwnStations_all(&stations))
			Page_addChoiceOf(items, &count, size, "Delete Station", MENU_DELETE);
		Page_addChoiceOf(items, &count, size, "Your Own Stations", MENU_HELP);
	} else if (at.page == PAGE_PLAYING) {
		Page_addChoiceOf(items, &count, size, "Playback Controls", CHOICE_BUTTONS);
	} else if (at.page != PAGE_HELP) {
		Page_addChoiceOf(items, &count, size, "Refresh List", MENU_REFRESH);
	}
	Page_addChoiceOf(items, &count, size, "Quit App", CHOICE_QUIT);
	return count;
}

static void menu_choice(SDL_Surface* screen, int id) {
	const Station* stations;
	at.dirty = true;
	switch (id) {
	case MENU_ADD:
		find_countries(screen, false);
		break;
	case MENU_DELETE:
		if (at.station >= 0 && at.station < OwnStations_all(&stations))
			ask_to_remove(stations[at.station].name, stations[at.station].url);
		break;
	case MENU_HELP:
		at.help_from = at.page;
		at.help_first = 0;
		go(PAGE_HELP);
		break;
	case MENU_REFRESH:
		if (at.page == PAGE_STATIONS)
			find_stations(screen, true);
		else
			find_countries(screen, true);
		break;
	}
}

PageEnd RadioModule_run(SDL_Surface* screen) {
	/* The sound may go on from another page; nothing on the screen does. */
	at.show_setting = STATUS_NONE;
	at.toast[0] = '\0';
	at.screen_off = at.tuning = false;
	remove_station.open = false;
	Dark_end();
	Dark_callOff();
	Dark_touched();
	go(PAGE_LIST);
	if (PlaybackService_activeSource(PlaybackService_global()) == PLAYBACK_SOURCE_RADIO && is_active())
		open_player_page();

	while (1) {
		Keys_poll();
		if (stay_dark(screen))
			continue;

		/* over the page, which waits */
		const bool answered = waiting && __atomic_load_n(&waiting->answered, __ATOMIC_ACQUIRE);
		if (answered) {
			take_answer();
		} else if (waiting && Keys_wentDown(KEYS_B)) {
			give_up();
		} else if (remove_station.open && (Keys_wentDown(KEYS_A) || Keys_wentDown(KEYS_B))) {
			if (Keys_wentDown(KEYS_A))
				remove_it();
			remove_station.open = false;
			at.dirty = true;
		} else if (!waiting && !remove_station.open) {
			MenuItem items[4];
			const int count = menu_items(items, (int)(sizeof(items) / sizeof(items[0])));
			PageInput global = Page_input(screen, &at.show_setting,
										  at.page == PAGE_PLAYING ? HELP_RADIO : 0, items, count, at.page == PAGE_PLAYING);
			at.dirty |= global.dirty;
			if (global.leave) {
				drop_player_page();
				Radio_free();
				return PAGE_QUIT;
			}
			if (global.chosen > 0)
				menu_choice(screen, global.chosen);
			if (global.taken) {
				if (global.present)
					UIApp_presentFrame(screen);
				Page_wait();
				continue;
			}
			switch (at.page) {
			case PAGE_LIST:
				if (!list_input(screen))
					return PAGE_BACK;
				break;
			case PAGE_PLAYING:
				playing_input();
				break;
			case PAGE_COUNTRIES:
				countries_input(screen);
				break;
			case PAGE_STATIONS:
				stations_input();
				break;
			case PAGE_HELP:
				help_input();
				break;
			}
		}
		if (Dark_isAnnounced())
			continue;

		Page_tend(&at.dirty, &at.show_setting);
		Page_tickToast(at.toast, at.toast_since, &at.dirty);
		if (at.dirty) {
			at.dirty = false;
			render(screen);
			UIApp_presentFrame(screen);
		} else if (at.page == PAGE_PLAYING && PlayerUI_tick()) {
			UISprites_present();
		}
		Page_wait();
	}
}
