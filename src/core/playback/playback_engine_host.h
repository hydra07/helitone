#ifndef PLAYBACK_ENGINE_HOST_H
#define PLAYBACK_ENGINE_HOST_H

#include "nxav/audio_engine.h"
#include "playback_service.h"

/* What the playback service wants to know from the sound callback (nxav/audio_engine.h). */

static inline bool playback_host_dark(void) {
	return PlaybackService_isAudioOnly(PlaybackService_global());
}

static inline void playback_host_rendered(uint64_t frames, int sample_rate) {
	PlaybackService_reportRenderedFrames(PlaybackService_global(), frames, sample_rate);
}

#if APP_DIAGNOSTICS
static inline void playback_host_called(uint64_t requested, uint64_t rendered, bool quiesced) {
	PlaybackService_noteAudioCallback(PlaybackService_global(), requested, rendered, requested - rendered,
									  quiesced || rendered < requested);
}
#else
#define playback_host_called NULL
#endif

static inline void PlaybackEngineHost_install(void) {
	static const AudioEngineHost host = {playback_host_dark, playback_host_rendered, playback_host_called};
	AudioEngine_setHost(&host);
}

#endif
