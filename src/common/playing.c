#include "playing.h"

#include <string.h>

#include "background.h"
#include "local_play.h"
#include "online_song.h"
#include "page.h"
#include "phone_source.h"
#include "platform/platform.h"
#include "playback/playback_service.h"
#include "radio.h"
#include "settings.h"
#include "station_lists.h"
#include "nxui/app/ui_action_sheet.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_sprites.h"

#define NOTICE_MS 240 /* until a notice has slid in */

bool Playing_read(PlaybackSnapshot* s) {
	PlaybackService* service = PlaybackService_global();
	return service && PlaybackService_readSnapshot(service, s);
}

static bool is_begun(const PlaybackSnapshot* s) {
	return s->state == PLAYBACK_STATE_LOADING || s->state == PLAYBACK_STATE_BUFFERING;
}

bool Playing_isOn(void) {
	PlaybackSnapshot s;
	return Playing_read(&s) && (is_begun(&s) || s.state == PLAYBACK_STATE_PLAYING || s.state == PLAYBACK_STATE_SEEKING ||
								s.state == PLAYBACK_STATE_TRANSITIONING);
}

static void send(PlaybackCommandType type, const PlaybackSnapshot* s) {
	const PlaybackCommand command = {.type = type, .session_id = s->session_id};
	PlaybackService_submit(PlaybackService_global(), &command);
}

bool Playing_toggle(void) {
	PlaybackSnapshot s;
	if (Playing_read(&s)) {
		const bool plays = s.state == PLAYBACK_STATE_PLAYING;
		if (s.source == PLAYBACK_SOURCE_RADIO ? plays || is_begun(&s) : plays) {
			if (s.source == PLAYBACK_SOURCE_RADIO)
				Radio_stop();
			else
				send(PLAYBACK_CMD_TOGGLE_PAUSE, &s);
			return true;
		}
		if (s.source != PLAYBACK_SOURCE_RADIO && s.state == PLAYBACK_STATE_PAUSED) {
			send(PLAYBACK_CMD_TOGGLE_PAUSE, &s);
			return true;
		}
	}
	const char* last = Radio_url();
	if (!last || !last[0])
		return false;
	Radio_play(last);
	return true;
}

void Playing_rest(void) {
	PlaybackSnapshot s;
	if (!Playing_read(&s))
		return;
	if (s.source == PLAYBACK_SOURCE_RADIO)
		Radio_stop();
	else
		send(PLAYBACK_CMD_PAUSE, &s);
}

static bool skip_station(int step) {
	const Station* stations;
	const int count = OwnStations_all(&stations), at = OwnStations_find(Radio_url());
	if (at < 0 || count < 2)
		return false;
	Radio_stop();
	Radio_play(stations[(at + step + count) % count].url);
	return true;
}

bool Playing_skip(int step) {
	PlaybackSnapshot s;
	if (!Playing_read(&s) || s.state == PLAYBACK_STATE_STOPPED || s.state == PLAYBACK_STATE_ERROR)
		return false;
	switch (s.source) {
	case PLAYBACK_SOURCE_RADIO:
		return skip_station(step);
	case PLAYBACK_SOURCE_PHONE:
		Phone_tell(step > 0 ? PHONE_NEXT : PHONE_PREVIOUS);
		return true;
	case PLAYBACK_SOURCE_LOCAL:
		if (step > 0)
			LocalPlay_next();
		else
			LocalPlay_previous();
		return true;
	default:
		return false;
	}
}

// ------------------------------------------------------------------ leaving

static bool left;
static char left_station[512];

/* Whether it can go on without the app. *why: a line for whoever wonders; NULL: there is nothing to say. */
static bool can_go_on(PlaybackSnapshot* s, const char** why) {
	*why = NULL;
	if (!Settings_get(SET_KEEP_PLAYING) || !Background_available() || !Playing_read(s) || s->state != PLAYBACK_STATE_PLAYING)
		return false;
	if (s->source != PLAYBACK_SOURCE_LOCAL && s->source != PLAYBACK_SOURCE_RADIO)
		*why = N_("Only songs and stations go on without the app");
	else if (OnlineSong_is(s->uri))
		*why = N_("A song from the net needs the app");
	else if (s->source == PLAYBACK_SOURCE_LOCAL && !Background_knows(s->source_format, s->uri))
		*why = N_("This kind of file needs the app");
	else if (System_now().port == SYSTEM_PORT_CONNECTED)
		*why = N_("A DAC on the bottom port needs the app"); /* the port is given back with it, and the speaker would go on */
	return *why == NULL;
}

bool Playing_mayLeave(SDL_Surface* screen) {
	PlaybackSnapshot s;
	const char* why;
	MenuItem items[2];
	int count = 0;
	if (!can_go_on(&s, &why))
		return true;
	Page_addChoice(items, &count, "Keep Playing", CHOICE_KEEP);
	Page_addChoice(items, &count, "Stop and Quit", CHOICE_STOP);
	UIActionSheet_open(items, count);
	UIActionSheet_render(screen);
	UISprites_present();
	return false;
}

bool Playing_leave(SDL_Surface* screen, bool say_why) {
	PlaybackSnapshot s;
	const char* why;
	if (!can_go_on(&s, &why)) {
		if (why && say_why)
			UIKit_notice(screen, why);
		return false;
	}
	left = true;
	snprintf(left_station, sizeof(left_station), "%s", s.source == PLAYBACK_SOURCE_RADIO ? Radio_url() : "");
	UIKit_notice(screen, "The music goes on");
	/* the panel shows the last frame until the next program has one of its own */
	for (const uint32_t end = SDL_GetTicks() + NOTICE_MS; (int32_t)(end - SDL_GetTicks()) > 0; SDL_Delay(8))
		UISprites_present();
	return true;
}

bool Playing_wasLeft(char* station, size_t size) {
	snprintf(station, size, "%s", left_station);
	return left;
}
