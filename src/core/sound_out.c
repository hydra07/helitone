#include "sound_out.h"

#include <SDL2/SDL.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "platform/platform.h"
#include "equalizer.h"
#include "playback/playback_service.h"
#include "settings.h"

#define USUAL_RATE 48000
#define LOOK_EVERY_MS 1000
#define HEADSET_MS 150 /* until it has what it was sent and is sure of it, more or less */

/* ------------------------------------------------------------- the device */

/* The device's own chip, past the system's mixer, which would make 48 kHz and 16 bits of every song: when each song is to be
 * played as it is, and nobody else is heard. */
static bool shares; /* from now on somebody else wants to be heard as well */

void SoundOut_share(void) {
	shares = true;
}

static bool has_chip(const AudioEngine* engine) {
	return AudioEngine_hasDevice(engine) && AudioEngine_isDirectUsb(engine) && !Output_isUsb();
}

static int own_chip(const SystemState* system) {
	return Settings_get(SET_SOURCE_RATE) && !shares && !system->is_taken ? system->chip : -1;
}

void SoundOut_choose(AudioEngine* engine, int bits, bool of_file) {
	const SystemState system = System_now();
	AudioEngine_setRoute(system.route);
	AudioEngine_setUsbOutput(engine, !of_file ? -1 : Output_isUsb() ? system.card
																	: own_chip(&system),
							 bits, Output_rateFor(USUAL_RATE));
}

int SoundOut_rate(AudioEngine* engine, int source_rate) {
	const bool known = source_rate > 0;
	if (known && AudioEngine_wantsUsbOutput(engine))
		return source_rate; /* a DAC is asked itself what it can do */
	return Output_rateFor(known && Settings_get(SET_SOURCE_RATE) ? source_rate : USUAL_RATE);
}

bool SoundOut_open(AudioEngine* engine, int rate) {
	const int buffer = Settings_get(SET_BUFFER);
	if (AudioEngine_configurationMatches(engine, rate, buffer))
		return true;
	const bool quiet = has_chip(engine); /* it goes from one rate to another: that is not to be heard */
	if (quiet)
		Volume_mute();
	const bool fine = AudioEngine_reopen(engine, rate, buffer, false, false) == 0 ||
					  AudioEngine_reopen(engine, SoundOut_rate(engine, 0), buffer, false, false) == 0;
	if (quiet)
		Volume_apply();
	return fine;
}

bool SoundOut_reopen(AudioEngine* engine, int rate) {
	/* The speaker's amplifier pops while one goes and the other comes. Not when the system plays something itself. */
	const bool quiet = (!AudioEngine_hasDevice(engine) && !Output_isTaken()) || has_chip(engine);
	if (quiet)
		Volume_mute();
	const bool fine = AudioEngine_reopen(engine, rate, Settings_get(SET_BUFFER), true, true) == 0;
	if (quiet)
		Volume_apply(); /* also when it did not open: the speaker would stay mute */
	return fine;
}

/* 2.5 dB for each step of the volume keys, and nothing at all at the last one */
static float part_of_step(int volume) {
	return volume <= 0 ? 0.0f : powf(10.0f, (float)(clamp(volume, 0, 20) - 20) * 2.5f / 20.0f);
}

/* As the listener wants it on this way out. Only made when something has changed. */
static void shape(AudioEngine* engine) {
	static unsigned stamp;
	static int way_before = -1, ears_before;
	const EqualizerWay way = Equalizer_wayNow();
	const int ears = way == EQUALIZER_SPEAKER ? EARS_WIDE : Settings_get(SET_EARS);
	const unsigned now = Equalizer_stamp();
	if (now == stamp && (int)way == way_before && ears == ears_before)
		return;
	SoundShape s;
	Equalizer_shape(way, &s);
	s.crossfeed = ears == EARS_NATURAL ? 0.6f : 0.0f;
	s.mono = ears == EARS_MONO;
	AudioEngine_setShape(engine, &s);
	stamp = now;
	way_before = (int)way;
	ears_before = ears;
}

void SoundOut_level(AudioEngine* engine, float part) {
	const SystemState system = System_now();
	AudioEngine_setSpeakerPolicy(engine, system.output == OUTPUT_SPEAKER, Settings_get(SET_BASS_FILTER), Settings_limiterThreshold());
	if (system.output == OUTPUT_USB && system.card_is_fixed)
		part *= part_of_step(system.volume);
	AudioEngine_setVolume(engine, part * (float)clamp(system.music, 0, 20) / 20.0f);
	shape(engine);
}

int SoundOut_waitingBlocks(const AudioEngine* engine) {
	return AudioEngine_isDirectUsb(engine) ? 3 : 2; /* of the four, or three, that there is room for */
}

int SoundOut_delayMs(const AudioEngine* engine) {
	const int rate = AudioEngine_sampleRate(engine), half_block = AudioEngine_bufferFrames(engine) * 500;
	const int queue = rate > 0 ? half_block * (SoundOut_waitingBlocks(engine) * 2 + 1) / rate : 0;
	return queue + (Output_isBluetooth() ? HEADSET_MS : 0);
}

/* ------------------------------------------------------------- its name */

static struct {
	PlaybackOutputRoute route; /* PLAYBACK_ROUTE_UNKNOWN: nobody has looked yet */
	char name[PLAYBACK_OUTPUT_DEVICE_MAX];
	uint32_t looked;
} known;

PlaybackOutputRoute SoundOut_route(void) {
	return Output_isUsb() ? PLAYBACK_ROUTE_USB_DAC : Output_isBluetooth() ? PLAYBACK_ROUTE_BLUETOOTH
																		  : PLAYBACK_ROUTE_SPEAKER;
}

const char* SoundOut_nameOf(PlaybackOutputRoute route) {
	return route == known.route ? known.name : "";
}

void SoundOut_name(bool anew) {
	const uint32_t now = SDL_GetTicks();
	if (!anew && known.route != PLAYBACK_ROUTE_UNKNOWN && now - known.looked < LOOK_EVERY_MS)
		return;
	const SystemState system = System_now();
	known.looked = now;
	known.route = SoundOut_route();
	snprintf(known.name, sizeof(known.name), "%s", known.route != PLAYBACK_ROUTE_USB_DAC ? "" : system.card_name[0] ? system.card_name
																													: "USB DAC");
	/* in any case: the service may have begun after the player */
	PlaybackService_updateOutputDevice(PlaybackService_global(), known.route, known.name);
}
