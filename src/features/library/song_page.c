#include "song_page.h"

#include <stdio.h>
#include <string.h>

#include "platform/platform.h"
#include "net_cover.h"
#include "covers.h"
#include "local_play.h"
#include "lyrics.h"
#include "online_rows.h"
#include "online_song.h"
#include "player.h"
#include "player_seek.h"
#include "playlist_choice.h"
#include "queue_page.h"
#include "settings.h"
#include "spectrum.h"
#include "thumbs.h"
#include "ui_app_theme.h"
#include "ui_lyrics.h"
#include "over_page.h"
#include "ui_player.h"
#include "ui_utils.h"
#include "module_search.h"
#include "nxapi/song_name.h"
#include "nxnet/net_file.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_player_layers.h"
#include "nxui/app/ui_sprites.h"
#include "playback/playback_service.h"

enum { MENU_QUEUE = 1,
	   MENU_ALIKE,
	   MENU_LIST,
	   MENU_SINGER };
#define STEP_MS 10000

static struct {
	bool dirty;
	StatusSign sign;
	unsigned revision; /* of the queue, as it is shown */
	bool waits;		   /* the net is slower than the song */
	char previous[128], next[128];
	bool names_due; /* somebody else had the queue */
} at;

static PlaybackState state_now(void) {
	PlaybackSnapshot now;
	return PlaybackService_readSnapshot(PlaybackService_global(), &now) ? now.state : PLAYBACK_STATE_STOPPED;
}

static bool has_stopped(void) {
	const PlaybackState state = state_now();
	return state == PLAYBACK_STATE_STOPPED || state == PLAYBACK_STATE_ERROR;
}

static bool is_heard(void) { /* or about to be */
	return !has_stopped() && state_now() != PLAYBACK_STATE_PAUSED;
}

/* Nothing of the page stays behind, on the screen or in memory. */
static void drop_pictures(void) {
	PlayerSeek_reset();
	UIPlayerLayers_releaseAll();
	PlayerUI_reset();
}

/* ------------------------------------------------------------- what is shown */

static bool look_around(void) {
	char previous[512], next[512];
	if (!LocalPlay_around(previous, next, sizeof(previous)))
		return false;
	at.previous[0] = at.next[0] = '\0';
	if (previous[0])
		name_of_song(previous, at.previous, sizeof(at.previous));
	if (next[0])
		name_of_song(next, at.next, sizeof(at.next));
	return true;
}

/* All of it when something about it has changed; in between only what moves. */
static void show(SDL_Surface* screen) {
	const unsigned revision = LocalPlay_revision();
	const bool waits = NetFile_waits();
	if (revision != at.revision || waits != at.waits || (at.names_due && look_around()))
		at.dirty = true;
	at.revision = revision;
	at.waits = waits;
	if (at.dirty) {
		int number, count;
		bool shuffle, repeat;
		at.dirty = false;
		at.names_due = !look_around();
		LocalPlay_place(&number, &count);
		LocalPlay_modes(&shuffle, &repeat);
		render_playing(screen, at.sign, shuffle, repeat, number, count, at.previous, at.next);
		(void)PlayerUI_tick(); /* what moves belongs to this frame too */
		UIApp_presentFrame(screen);
	} else if (PlayerUI_tick())
		UISprites_present();
}

/* ------------------------------------------------------------- the dark: only the sound goes on */

/* How to wake it is said first. The plan of the visualiser and all pictures go; they come back with the first frame. */
static void say_goodnight(SDL_Surface* screen) {
	drop_pictures();
	Spectrum_quitNoPresent();
	Screen_clear();
	Over_goesDark(screen);
	UIApp_presentFrame(screen);
}

static void listen_to_headset(void) {
	for (MediaKey key; (key = Keys_media()) != MEDIA_NONE;)
		key == MEDIA_PLAY ? LocalPlay_pauseOrPlay() : key == MEDIA_NEXT ? LocalPlay_next()
																		: LocalPlay_previous();
}

/* True: it is dark, or about to be, and there is nothing else to do in this pass. A song that ends in the dark leaves
 * it dark. */
static bool pass_in_the_dark(SDL_Surface* screen) {
	if (Dark_is()) {
		listen_to_headset();
		if (!Dark_wakePressed()) {
			Dark_wait();
			return true;
		}
		Dark_end();
		Dark_touched();
		if (!has_stopped())
			Spectrum_init();
		PlayerUI_clearVisualSnapshot();
		at.dirty = true;
		return true;
	}
	if (!Dark_isAnnounced())
		return false;
	if (Dark_isDue()) {
		drop_pictures();
		Screen_clear();
		UIApp_presentFrame(screen);
		Dark_begin();
	}
	Page_wait();
	return true;
}

/* ------------------------------------------------------------- its menu */

static int menu_of(MenuItem* items, int most) {
	PlaybackSnapshot now;
	int count = 0;
	if (!PlaybackService_readSnapshot(PlaybackService_global(), &now) || now.source != PLAYBACK_SOURCE_LOCAL)
		return 0;
	Page_addChoiceOf(items, &count, most, "Up Next", MENU_QUEUE);
	if (OnlineSong_is(now.uri)) {
		OnlineRows_menu(now.uri, items, &count, most);
	} else {
		if (!LocalPlay_goesOnAlike())
			Page_addChoiceOf(items, &count, most, "Go On With Songs Like This", MENU_ALIKE);
		Page_addChoiceOf(items, &count, most, "Add to Playlist", MENU_LIST);
	}
	if (now.secondary_title[0])
		Page_addChoiceOf(items, &count, most, "More by This Singer", MENU_SINGER);
	Page_addChoiceOf(items, &count, most, "Playback Controls", CHOICE_BUTTONS);
	return count;
}

/* The first of them, if there are more */
static PageEnd see_singer(SDL_Surface* screen, const PlaybackSnapshot* now) {
	char singer[sizeof(now->secondary_title)], name[sizeof(now->title)];
	snprintf(singer, sizeof(singer), "%s", now->secondary_title);
	snprintf(name, sizeof(name), "%s", now->title);
	SongName_forSearch(name, singer);
	return SearchModule_runFor(screen, OnlineSong_is(now->uri) ? SEARCH_ONLINE : SEARCH_CARD, singer);
}

/* False: the app is to be left. */
static bool chosen(SDL_Surface* screen, int id) {
	PlaybackSnapshot now;
	const char* said = NULL;
	at.dirty = true;
	if (!PlaybackService_readSnapshot(PlaybackService_global(), &now))
		return true;
	if (id == MENU_SINGER) {
		drop_pictures();
		if (see_singer(screen, &now) == PAGE_QUIT)
			return false;
		PlayerUI_reset();
		Spectrum_init();
	} else if (id == MENU_ALIKE) {
		if (!Page_goOnline(screen))
			return true;
		LocalPlay_goOnAlike();
		said = "Songs like this one come next";
	} else if (id == MENU_QUEUE) {
		drop_pictures();
		if (QueuePage_run(screen) == PAGE_QUIT)
			return false;
		PlayerUI_reset();
		Spectrum_init();
	} else if (id == MENU_LIST) {
		said = PlaylistChoice_run(screen, now.uri, now.title, false);
	} else
		(void)OnlineRows_chosen(screen, now.uri, id, &said);
	if (said)
		PlayerUI_showNotice(said);
	return true;
}

/* ------------------------------------------------------------- its buttons */

/* The picture answers at once, the sound a moment later. */
static void skip(bool on) {
	PlayerUI_pressed(on ? PLAYER_BUTTON_NEXT : PLAYER_BUTTON_PREVIOUS);
	on ? LocalPlay_next() : LocalPlay_previous();
}

/* A plays and pauses, whatever is on the page; only from a line that was chosen by hand it plays on. */
static void press_a(void) {
	LyricLine line;
	const int by_hand = PlayerUI_browsedLine();
	if (by_hand < 0) {
		PlayerUI_pressed(PLAYER_BUTTON_PLAY);
		LocalPlay_pauseOrPlay();
	} else if (Lyrics_getState() == LYRICS_TIMED && Lyrics_getLine(by_hand, &line)) {
		LocalPlay_seek(line.start_ms);
		PlayerUI_leaveBrowsing();
	}
}

static void change_mode(bool is_shuffle) {
	bool shuffle, repeat;
	LocalPlay_modes(&shuffle, &repeat);
	LocalPlay_setModes(shuffle ^ is_shuffle, repeat ^ !is_shuffle);
	PlayerUI_showNotice(is_shuffle ? (shuffle ? "Shuffle off" : "Shuffle on") : repeat ? "Repeat off"
																					   : "Repeat on");
}

/* True: something was pressed that the page has a use for. UP and DOWN go through the words where they show, else to the
 * next and the previous song; LEFT and RIGHT through the song. */
static bool take_buttons(void) {
	const int vertical = Keys_repeats(KEYS_UP) ? -1 : Keys_repeats(KEYS_DOWN) ? 1
																			  : 0;
	const int sideways = Keys_repeats(KEYS_LEFT) ? -1 : Keys_repeats(KEYS_RIGHT) ? 1
																				 : 0;
	if (Keys_wentDown(KEYS_A)) {
		press_a();
	} else if (vertical && Settings_get(SET_WORDS)) {
		return PlayerUI_browseLyrics(vertical);
	} else if (Keys_wentDown(KEYS_UP | KEYS_DOWN)) {
		skip(Keys_wentDown(KEYS_UP));
	} else if (sideways) {
		PlayerSeek_step(PLAYBACK_SOURCE_LOCAL, sideways * STEP_MS);
	} else if (Keys_wentDown(KEYS_L1 | KEYS_R1)) {
		skip(Keys_wentDown(KEYS_R1));
	} else if (Keys_wentDown(KEYS_X | KEYS_Y)) {
		change_mode(Keys_wentDown(KEYS_X));
	} else if (Keys_wentDown(KEYS_L2 | KEYS_FN1) && Settings_get(SET_WORDS) && Gpu_can(GPU_TURNS)) { /* another shape: of what is on the page */
		Settings_step(SET_WORDS_LOOK, 1);
		PlayerUI_showNotice(Settings_label(SET_WORDS_LOOK));
	} else if (Keys_wentDown(KEYS_L2 | KEYS_FN1)) {
		PlayerUI_nextVisualizer();
	} else if (Keys_wentDown(KEYS_R2 | KEYS_FN2)) { /* the cover or the words: the next songs keep to it */
		PlayerUI_leaveBrowsing();
		Settings_set(SET_WORDS, !Settings_get(SET_WORDS));
	} else
		return false;
	return true;
}

/* ------------------------------------------------------------- the page */

/* Back to where it came from; what plays goes on. */
static void close_page(void) {
	drop_pictures();
	Lyrics_clear();
	Spectrum_quitNoPresent();
	if (has_stopped()) {
		LocalPlay_noteFailure();
		Player_stop();
		LocalPlay_drop();
		PlayerUI_clearVisualSnapshot();
	}
}

PageEnd SongPage_run(SDL_Surface* screen) {
	at.dirty = true;
	at.sign = STATUS_NONE;
	drop_pictures();
	Dark_end();
	Dark_callOff();
	Dark_touched();
	if (!has_stopped())
		Spectrum_init();

	while (1) {
		Keys_poll();
		if (pass_in_the_dark(screen))
			continue;
		MenuItem items[8];
		const int count = menu_of(items, 8);
		const PageInput global = Page_input(screen, &at.sign, HELP_MUSIC, items, count, true);
		if (global.leave || (global.chosen && !chosen(screen, global.chosen))) {
			drop_pictures(); /* the sound ends in main(), which keeps the place in the song */
			Lyrics_clear();
			Spectrum_quitNoPresent();
			return PAGE_QUIT;
		}
		at.dirty |= global.dirty;
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}

		if (has_stopped())
			break;
		Awake_forPlaying(is_heard()); /* one that pauses does not keep the device awake */
		PlayerSeek_tick();
		if (Keys_anyDown())
			Dark_touched();
		if (Keys_wentDown(KEYS_B)) {
			if (PlayerUI_browsedLine() < 0)
				break;
			PlayerUI_leaveBrowsing();
			at.dirty = true;
		} else if (Keys_tapped(KEYS_SELECT, SDL_GetTicks())) {
			Dark_announce();
		} else
			at.dirty |= take_buttons();
		if (Dark_isAnnounced() || (is_heard() && Dark_comes())) {
			say_goodnight(screen);
			Page_wait();
			continue;
		}

		Page_tend(&at.dirty, &at.sign);
		at.dirty |= NetCover_poll();
		at.dirty |= Thumbs_poll();
		at.dirty |= PlayerUI_captureVisualSnapshot();
		show(screen);
		Page_wait();
	}
	close_page();
	return PAGE_BACK;
}
