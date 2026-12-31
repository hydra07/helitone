#include "dark.h"

#include <string.h>

#include "awake.h"
#include "covers.h"
#include "downloader.h"
#include "lyrics.h"
#include "name_cover.h"
#include "net_cover.h"
#include "over_page.h"
#include "pace.h"
#include "page.h"
#include "platform/platform.h"
#include "playback/playback_service.h"
#include "playing.h"
#include "settings.h"
#include "shows.h"
#include "sleep_timer.h"
#include "spectrum.h"
#include "storage.h"
#include "thumbs.h"
#include "ui_settings.h"
#include "wifi_rest.h"
#include "youtube_podcast.h"
#include "ytdlp_updater.h"
#include "online.h"
#include "nxnet/net_file.h"
#include "nxui/app/ui_action_sheet.h"
#include "nxui/app/ui_panel.h"
#include "nxui/app/ui_player_layers.h"
#include "nxui/app/ui_wait.h"

#define ANNOUNCED_MS 4000
/* How often the state of the system is looked at, seen and in the dark. The battery's is right again soon after; a
 * headset that is pulled out is to be noticed in any case. */
#define STATE_S 5
#define STATE_DARK_S 10
#define BRIDGE_MS 100
#define BRIDGE_DARK_MS 500

static volatile bool dark; /* atomic, and so is the next */
static volatile uint32_t count;
static bool announced, unlit;
static uint32_t announced_at, touched_at;

// ------------------------------------------------------------------ it comes

void Dark_touched(void) {
	touched_at = SDL_GetTicks();
}

uint32_t Dark_untouchedMs(void) {
	return SDL_GetTicks() - touched_at;
}

void Dark_announce(void) {
	announced = true;
	announced_at = SDL_GetTicks();
}

bool Dark_isAnnounced(void) {
	return announced;
}

bool Dark_comes(void) {
	const uint32_t after = (uint32_t)Settings_get(SET_SCREEN_OFF) * 1000;
	if (announced)
		return false;
	if (Awake_takeTap()) {
		Power_light(false); /* at once. What the page still says about it nobody sees, and it is due already */
		Dark_announce();
		announced_at -= ANNOUNCED_MS;
		return true;
	}
	if (!after || Dark_untouchedMs() < after)
		return false;
	Dark_announce();
	return true;
}

bool Dark_isDue(void) {
	if (!announced || SDL_GetTicks() - announced_at < ANNOUNCED_MS)
		return false;
	announced = false;
	return true;
}

// ------------------------------------------------------------------ it is dark

bool Dark_is(void) {
	return __atomic_load_n(&dark, __ATOMIC_ACQUIRE);
}

volatile bool* Dark_flag(void) {
	return &dark;
}

uint32_t Dark_count(void) {
	return __atomic_load_n(&count, __ATOMIC_ACQUIRE);
}

bool Dark_notSince(uint32_t then) {
	return !Dark_is() && Dark_count() == then;
}

/* Everyone who works for the eye. What is under way stops where it can go on later. */
static void tell_all(bool on) {
	static void (*const all[])(bool) = {Downloader_setAudioOnly, YtdlpUpdater_setAudioOnly, YTP_setAudioOnly, Shows_setDark, Thumbs_setAudioOnly,
										NetCover_setDark, Covers_setAudioOnly, Lyrics_setDark, Storage_setAudioOnly, UISettings_setAudioOnly};
	PlaybackService* service = PlaybackService_global();
	const PlaybackDisplayMode mode = on ? PLAYBACK_DISPLAY_AUDIO_ONLY : PLAYBACK_DISPLAY_VISIBLE;
	if (service) {
		const PlaybackCommand command = {.type = PLAYBACK_CMD_SET_DISPLAY_MODE, .data.display_mode = mode};
		PlaybackService_setDisplayModeHint(service, mode);
		PlaybackService_submit(service, &command);
	}
	for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++)
		all[i](on);
	State_every(on ? STATE_DARK_S : STATE_S, !on);
	System_pace(on ? BRIDGE_DARK_MS : BRIDGE_MS);
	NetFile_ahead(on ? Online_memory() / 4 * 3 : 0); /* an episode of an hour, too, in one go */
}

void Dark_begin(void) {
	if (Dark_is())
		return;
	Pace_dark(true);
	unlit = false;
	NameCover_release();
	__atomic_store_n(&dark, true, __ATOMIC_RELEASE);
	__atomic_add_fetch(&count, 1, __ATOMIC_ACQ_REL);
	tell_all(true);
	Power_light(false);
	UIPanel_sleep();
}

void Dark_end(void) {
	if (!Dark_is())
		return;
	UIPanel_wake(); /* it takes about as long as the first frame */
	UIWait_end();
	Pace_dark(false);
	unlit = true;
	__atomic_store_n(&dark, false, __ATOMIC_RELEASE);
	tell_all(false);
	WifiRest_tick(); /* it is on its way before anybody asks for something */
	Awake_lightAgain();
}

void Dark_light(void) {
	if (unlit && !Dark_is()) {
		unlit = false;
		Power_light(true);
	}
}

bool Dark_wakePressed(void) {
	return Page_isToLeave() || Awake_wakes() || (Keys_isDown(KEYS_SELECT) && Keys_isDown(KEYS_A));
}

void Dark_wait(void) {
	if (!Dark_is())
		return;
	Pace_darkPass();
	Page_tickTimer();
	const PageStation station = Page_tickWifi();
	Awake_tickDark();
	const uint32_t timer = SleepTimer_rest(SDL_GetTicks());
	uint32_t rest = Keys_anyDown() || station == STATION_AWAITED ? 100 : station == STATION_PLAYS ? 250
																								  : 1000;
	rest = timer < rest ? timer : rest;
	(void)UIWait_forButton(rest > 20 ? (int)rest : 20);
}

// ------------------------------------------------------------------ over a page without a player

static struct {
	bool on, painted;
} over;

void Dark_callOff(void) {
	announced = over.on = over.painted = false;
}

bool Dark_isOverPage(void) {
	return over.on;
}

bool Dark_overPage(SDL_Surface* screen, bool player_page, PageInput* in) {
	if (!over.on) {
		if (player_page)
			return false;
		const bool plays = Playing_isOn();
		if (Keys_anyDown())
			Dark_touched();
		Awake_forPlaying(plays);
		if (!plays || Page_isCovered() || !Dark_comes())
			return false;
		over.on = true;
		over.painted = false;
	} else if (Dark_is()) { /* the music may end now: that is no reason to light up */
		if (Dark_wakePressed()) {
			over.on = false;
			Dark_end();
			Dark_touched();
			in->dirty = true;
		}
		in->taken = true;
		return true;
	} else if (Dark_isDue()) {
		Dark_begin();
		in->taken = true;
		return true;
	}
	in->taken = true;
	if (!over.painted) {
		UIPlayerLayers_releaseAll();
		Spectrum_quitNoPresent();
		Screen_clear();
		Over_goesDark(screen);
		over.painted = in->present = true;
	}
	return true;
}
