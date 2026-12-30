#include "player_seek.h"

#include "platform/platform.h"
#include "page.h"
#include "ui_player.h"
#include "playback/playback_service.h"
#include "nxui/app/ui_player_seek.h"

static UIPlayerSeek gesture;
static PlaybackSourceType gesture_source;

void PlayerSeek_reset(void) {
	UIPlayerSeek_reset(&gesture);
}

/* What plays, as long as it is something that can be sought. */
static bool read_playing(PlaybackSourceType source, PlaybackSnapshot* playing) {
	return PlaybackService_readSnapshot(PlaybackService_global(), playing) && playing->source == source &&
		   !playing->command_pending && playing->state != PLAYBACK_STATE_STOPPED && playing->state != PLAYBACK_STATE_ERROR;
}

void PlayerSeek_tick(void) {
	PlaybackSnapshot playing;
	const uint32_t now = SDL_GetTicks();
	if (!gesture.active)
		return;
	if (!gesture.pending && now - gesture.last_input_ms > UI_PLAYER_SEEK_GESTURE_MS) {
		PlayerSeek_reset(); /* nothing to ask the service for once it has settled */
		return;
	}
	if (Dark_is() || !read_playing(gesture_source, &playing) || playing.session_id != gesture.session_id) {
		PlayerSeek_reset();
		return;
	}
	if (!UIPlayerSeek_due(&gesture, Keys_isDown(KEYS_LEFT) || Keys_isDown(KEYS_RIGHT), now))
		return;
	PlaybackCommand command = {0};
	command.type = PLAYBACK_CMD_SEEK_ABSOLUTE;
	/* never on to a song that has taken this one's place since */
	command.session_id = gesture.session_id;
	command.data.position_ms = gesture.target_ms;
	if (!PlaybackService_submit(PlaybackService_global(), &command)) {
		PlayerSeek_reset();
		PlayerUI_showNotice("Seek unavailable");
		return;
	}
	UIPlayerSeek_submitted(&gesture, now);
}

void PlayerSeek_step(PlaybackSourceType source, int delta_ms) {
	PlaybackSnapshot playing;
	if (Dark_is() || !read_playing(source, &playing))
		return;
	gesture_source = source;
	UIPlayerSeek_step(&gesture, playing.session_id, playing.position_ms, playing.duration_ms, delta_ms, SDL_GetTicks());
	PlayerUI_showSeekFeedback(gesture.target_ms - gesture.origin_ms, gesture.target_ms);
	PlayerUI_pressed(PLAYER_BUTTON_SEEK);
	PlayerSeek_tick();
}
