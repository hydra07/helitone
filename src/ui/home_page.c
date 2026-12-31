#include "home_page.h"

#include <stdio.h>
#include <string.h>

#include "platform/platform.h"
#include "home.h"
#include "local_play.h"
#include "page.h"
#include "net_cover.h"
#include "resume.h"
#include "thumbs.h"
#include "ui_app_theme.h"
#include "nxui/app/ui_dock.h"
#include "nxui/app/ui_sprites.h"
#include "playback/playback_service.h"

#define MENU_CLEAR 1
#define SECTIONS_BESIDE 4
#define SETTLED_MS 300 /* what takes a while is only read when the page has come in */

static struct {
	HomeFirst first;
	bool dirty;
	StatusSign sign;
	/* what the first place says */
	uint64_t session;
	PlaybackState state;
	char title[PLAYBACK_TITLE_MAX], by[PLAYBACK_TITLE_MAX];
	unsigned queue;
	char toast[128];
	uint32_t toast_since;
} at;

static HomeChoice left_at = HOME_PLAYER;
static bool left_playing, station_waits;

void HomePage_say(const char* text) {
	if (!text)
		return;
	snprintf(at.toast, sizeof(at.toast), "%s", text);
	at.toast_since = SDL_GetTicks();
}

bool HomePage_stationWaits(void) {
	PlaybackSnapshot now;
	station_waits &= PlaybackService_readSnapshot(PlaybackService_global(), &now) && now.source == PLAYBACK_SOURCE_RADIO;
	return station_waits;
}

static HomeFirst first_now(void) {
	ResumePlace last;
	return PlaybackService_isPlaying(PlaybackService_global()) || HomePage_stationWaits() ? HOME_FIRST_NOW : Resume_place(&last) ? HOME_FIRST_LAST
																																 : HOME_FIRST_NOTHING;
}

/* A place on the dock is a choice, one further on when nothing stands in the first one. */
static int place_of(HomeChoice choice) {
	return (int)choice - (at.first == HOME_FIRST_NOTHING);
}

static void set_places(int selected) {
	UIDock* dock = Home_dock();
	const int count = SECTIONS_BESIDE + (at.first != HOME_FIRST_NOTHING);
	UIDock_reset(dock, count);
	dock->selected = selected;
	UIDock_setCount(dock, count); /* it rests there at once */
	at.dirty = true;
}

/* It opens where it was left, so that the way back from a section ends on that one; but what has begun to play
 * meanwhile comes first. */
static void open_page(void) {
	Home_open();
	at.first = first_now();
	const bool new_sound = at.first == HOME_FIRST_NOW && !left_playing;
	set_places(left_at == HOME_PLAYER || new_sound ? 0 : place_of(left_at));
	at.queue = LocalPlay_stamp();
	at.session = 0;
	at.sign = STATUS_NONE;
}

/* When there is something in the first place now, or nothing any more, all others move: what is chosen stays the same. */
static void follow_first(void) {
	const HomeFirst first = first_now();
	if (first == at.first)
		return;
	const HomeChoice chosen = (HomeChoice)(Home_dock()->selected + (at.first == HOME_FIRST_NOTHING));
	at.first = first;
	set_places(place_of(chosen) < 0 ? 0 : place_of(chosen));
}

/* The page says what plays and what comes next; its clock goes by itself. */
static void follow_sound(void) {
	PlaybackSnapshot now;
	const unsigned queue = LocalPlay_stamp();
	if (at.first != HOME_FIRST_NOW || !PlaybackService_readSnapshot(PlaybackService_global(), &now))
		return;
	if (queue != at.queue || now.session_id != at.session || now.state != at.state || strcmp(now.title, at.title) != 0 || strcmp(now.secondary_title, at.by) != 0)
		at.dirty = true;
	at.queue = queue;
	at.session = now.session_id;
	at.state = now.state;
	snprintf(at.title, sizeof(at.title), "%s", now.title);
	snprintf(at.by, sizeof(at.by), "%s", now.secondary_title);
}

static int menu_of(MenuItem* items) {
	int count = 0;
	if (at.first != HOME_FIRST_NOTHING)
		Page_addChoiceOf(items, &count, 2, at.first == HOME_FIRST_NOW ? "Stop Playback" : "Clear History", MENU_CLEAR);
	Page_addChoiceOf(items, &count, 2, "Quit App", CHOICE_QUIT);
	return count;
}

static void clear_first(void) {
	station_waits = false;
	if (at.first == HOME_FIRST_NOW)
		PlaybackService_stopActive(PlaybackService_global());
	else
		Resume_forget();
	at.dirty = true;
}

static void show(SDL_Surface* screen, uint32_t opened) {
	if (at.dirty) {
		at.dirty = false;
		Home_render(screen, at.sign, at.toast, at.toast_since, at.first);
		UIApp_presentFrame(screen);
	} else if (Home_tick())
		UISprites_present();
	else if (SDL_GetTicks() - opened > SETTLED_MS && Home_loadMore())
		at.dirty = true;
}

HomeChoice HomePage_run(SDL_Surface* screen) {
	const uint32_t opened = SDL_GetTicks();
	open_page();
	while (1) {
		Keys_poll();
		if (!Dark_is()) {
			follow_first();
			follow_sound();
			at.dirty |= NetCover_poll();
			at.dirty |= Thumbs_poll();
		}
		MenuItem items[2];
		const int count = menu_of(items);
		const PageInput global = Page_input(screen, &at.sign, 0, items, count, false);
		if (global.leave)
			return HOME_LEAVE;
		at.dirty |= global.dirty;
		if (global.chosen == MENU_CLEAR)
			clear_first();
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}

		RowListAction action;
		at.dirty |= Home_handleInput(&action);
		if (action.type == ROWLIST_ACTIVATED) {
			left_at = (HomeChoice)(action.index + (at.first == HOME_FIRST_NOTHING));
			left_playing = at.first == HOME_FIRST_NOW;
			return left_at;
		}
		if (action.type == ROWLIST_BUTTON && action.btn == KEYS_X) {
			left_at = (HomeChoice)(Home_dock()->selected + (at.first == HOME_FIRST_NOTHING));
			left_playing = at.first == HOME_FIRST_NOW;
			return HOME_SEARCH;
		}
		if (action.type == ROWLIST_BACK && Playing_mayLeave(screen))
			return HOME_LEAVE;
		/* what plays is paused and skipped from every place */
		if (at.first == HOME_FIRST_NOW && action.type == ROWLIST_BUTTON && action.btn == KEYS_Y && Playing_toggle())
			at.dirty = station_waits = true;
		else if (at.first == HOME_FIRST_NOW && Keys_wentDown(KEYS_L1 | KEYS_R1))
			at.dirty |= Playing_skip(Keys_wentDown(KEYS_R1) ? 1 : -1);

		Page_tend(&at.dirty, &at.sign);
		Page_tickToast(at.toast, at.toast_since, &at.dirty);
		at.dirty |= UIApp_pageTransitionNeedsRender();
		if (!Dark_is())
			show(screen, opened);
		Page_wait();
	}
}
