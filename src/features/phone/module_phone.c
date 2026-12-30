#include "module_phone.h"

#include <stdio.h>
#include <string.h>

#include "platform/platform.h"
#include "net_cover.h"
#include "covers.h"
#include "lyrics.h"
#include "phone_source.h"
#include "player.h"
#include "player_seek.h"
#include "spectrum.h"
#include "over_page.h"
#include "ui_player.h"
#include "nxui/app/ui_effects.h"
#include "nxui/app/ui_player_layers.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_sprites.h"

#define COVER_LATE_MS 1600 /* a little more than the page itself waits with the last cover */

static bool wished;

void PhoneModule_wish(void) {
	wished = true;
}
bool PhoneModule_wishes(void) {
	return wished;
}
bool PhoneModule_takeWish(void) {
	const bool was = wished;
	wished = false;
	return was;
}

/* The words stay open from one time to the next, as on the page of the library. */
static bool words, screen_off;

static void drop_page(void) {
	UIPlayerLayers_releaseAll();
	PlayerUI_reset();
	Spectrum_quitNoPresent();
}

static void wait_turn(void) {
	if (Dark_is())
		Dark_wait();
	else
		Page_wait();
}

/* True while the screen is off, or says that it is about to be. */
static bool stay_dark(SDL_Surface* screen, bool* dirty) {
	if (Dark_isAnnounced()) {
		if (Dark_isDue()) {
			screen_off = true;
			drop_page();
			Screen_clear();
			UIApp_presentFrame(screen);
			Dark_begin();
		} else if (*dirty) {
			drop_page();
			Screen_clear();
			Over_goesDark(screen);
			UIApp_presentFrame(screen);
			*dirty = false;
		}
		wait_turn();
		return true;
	}
	if (!screen_off)
		return false;
	if (Dark_wakePressed()) {
		screen_off = false;
		Dark_end();
		Dark_touched();
		Spectrum_init();
		*dirty = true;
		return true;
	}
	MediaKey event;
	while ((event = Keys_media()) != MEDIA_NONE) {
		if (event == MEDIA_PLAY)
			(void)Playing_toggle();
		else if (event == MEDIA_NEXT || event == MEDIA_PREVIOUS)
			(void)Playing_skip(event == MEDIA_NEXT ? 1 : -1);
	}
	wait_turn();
	return true;
}

static void render(SDL_Surface* screen, StatusSign show_setting) {
	static char before[256], after[256];
	PhoneSnapshot phone;
	Phone_read(&phone);
	PhoneSource_around(before, after, sizeof(before));
	const PlayerPage page = {.kind = phone.sender, .from = phone.app, .title = phone.title[0] ? NULL : phone.sender, .text = phone.title[0] ? NULL : "", .detail = phone.title[0] ? NULL : "", .cover_name = phone.artist[0] ? phone.artist : phone.sender, .previous = before[0] ? before : NULL, .next = after[0] ? after : NULL, .words = words, .no_words = "No lyrics for this song", .music = true, .elsewhere = true, .duration_ms = phone.duration_ms};
	PlayerUI_render(screen, show_setting, &page);
	(void)PlayerUI_tick(); /* what moves belongs to this frame too */
}

/* A plays and pauses; from a line of the lyrics that was chosen by hand it goes on. */
static void confirm(void) {
	LyricLine line;
	const int chosen = PlayerUI_browsedLine();
	if (chosen < 0) {
		PlayerUI_pressed(PLAYER_BUTTON_PLAY);
		(void)Playing_toggle();
	} else if (Lyrics_getState() == LYRICS_TIMED && Lyrics_getLine(chosen, &line)) {
		const PlaybackCommand command = {.type = PLAYBACK_CMD_SEEK_ABSOLUTE, .data.position_ms = line.start_ms};
		PlayerSeek_reset();
		(void)PlaybackService_submit(PlaybackService_global(), &command);
		PlayerUI_leaveBrowsing();
	}
}

/* False: back */
static bool input(bool* dirty) {
	/* The buttons are those of the songs' page (song_page.c), these two as well */
	const bool up = Keys_repeats(KEYS_UP), down = Keys_repeats(KEYS_DOWN);
	const bool moved = !words && (Keys_wentDown(KEYS_UP) || Keys_wentDown(KEYS_DOWN));
	PlayerSeek_tick();
	Awake_forPlaying(PlaybackService_isPlaying(PlaybackService_global()));
	if (Keys_anyDown())
		Dark_touched();
	if (Keys_wentDown(KEYS_A)) {
		confirm();
	} else if (words && (up || down)) {
		(void)PlayerUI_browseLyrics(up ? -1 : 1);
	} else if (Keys_wentDown(KEYS_L1) || Keys_wentDown(KEYS_R1) || moved) {
		const int step = Keys_wentDown(KEYS_R1) || Keys_wentDown(KEYS_UP) ? 1 : -1;
		PlayerUI_pressed(step > 0 ? PLAYER_BUTTON_NEXT : PLAYER_BUTTON_PREVIOUS);
		(void)Playing_skip(step);
	} else if (Keys_repeats(KEYS_LEFT) || Keys_repeats(KEYS_RIGHT)) {
		PlayerSeek_step(PLAYBACK_SOURCE_PHONE, Keys_repeats(KEYS_LEFT) ? -10000 : 10000);
	} else if (Keys_wentDown(KEYS_R2) || Keys_wentDown(KEYS_FN2)) {
		PlayerUI_leaveBrowsing();
		words = !words;
	} else if (Keys_wentDown(KEYS_L2) || Keys_wentDown(KEYS_FN1)) {
		PlayerUI_nextVisualizer();
	} else if (Keys_wentDown(KEYS_B)) {
		if (PlayerUI_browsedLine() < 0)
			return false;
		PlayerUI_leaveBrowsing();
	} else if (Keys_tapped(KEYS_SELECT, SDL_GetTicks())) {
		Dark_announce();
	} else {
		if (PlaybackService_isPlaying(PlaybackService_global()) && Dark_comes())
			*dirty = true;
		return true;
	}
	*dirty = true;
	return true;
}

PageEnd PhoneModule_run(SDL_Surface* screen) {
	StatusSign show_setting = STATUS_NONE;
	PageEnd reason = PAGE_BACK;
	uint32_t shown = Phone_revision();
	uint32_t song = 0, since = SDL_GetTicks();
	bool dirty = true, settled = false;
	screen_off = false;
	Dark_end();
	Dark_callOff();
	Dark_touched();
	PhoneSource_hold();
	PlayerUI_reset();
	Spectrum_init();
	while (1) {
		Keys_poll();
		if (stay_dark(screen, &dirty))
			continue;
		MenuItem items[2];
		int count = 0;
		Page_addChoice(items, &count, "Playback Controls", CHOICE_BUTTONS);
		Page_addChoice(items, &count, "Quit App", CHOICE_QUIT);
		const PageInput global = Page_input(screen, &show_setting, HELP_PHONE, items, count, true);
		(void)PhoneModule_takeWish(); /* it is here already */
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
		if (!input(&dirty) || !PhoneSource_isActive(NULL)) /* left, or the phone has gone */
			break;
		if (Dark_isAnnounced())
			continue;
		dirty |= NetCover_poll();
		dirty |= Covers_poll();
		if (song != Phone_song()) {
			song = Phone_song();
			PlayerSeek_reset();
			since = SDL_GetTicks();
			settled = false;
		} else if (!settled && SDL_GetTicks() - since > COVER_LATE_MS) { /* none has come: the one made of the name */
			settled = dirty = true;
		}
		dirty |= PlayerUI_captureVisualSnapshot() || shown != Phone_revision();
		shown = Phone_revision();
		Page_tend(&dirty, &show_setting);
		if (dirty) {
			dirty = false;
			render(screen, show_setting);
			UIApp_presentFrame(screen);
		} else if (PlayerUI_tick()) {
			UISprites_present();
		}
		Page_wait();
	}
	PlayerSeek_reset();
	drop_page();
	Awake_forPlaying(PlaybackService_isPlaying(PlaybackService_global()));
	return reason;
}
