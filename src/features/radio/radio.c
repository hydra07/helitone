#include "radio.h"

#include <pthread.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "platform/platform.h"
#include "net_cover.h"
#include "nxapi/hls.h"
#include "nxav/audio_pcm.h"
#include "nxav/icy_title.h"
#include "nxav/live_decoder.h"
#include "nxav/resampler.h"
#include "nxav/ts_sound.h"
#include "nxnet/http.h"
#include "nxui/app/ui_language.h"
#include "playback/playback_service.h"
#include "player.h"
#include "sound_ring.h"

#define RING (1u << 19) /* 11 s at 48 kHz */
/* A piece of a station has more in it than there is room for. Above FULL the thread sleeps until REFILL, a second later:
 * it wakes about once a second then, and not for every frame. */
#define FULL (RING / 10 * 9)
#define REFILL (RING / 10 * 8)
/* The sound begins with so much in the ring, and with so much again after that has run dry: one pause on a bad net, and
 * no stutter. */
#define BEGIN (48000u * 3 / 2)
#define RISE (48000 / 50) /* frames in which it gets as loud as it is */

#define WAKE_BYTES 4096 /* a station sends packets of 1.4 KB: three of them are one time awake */
#define SILENCE_MS 8000 /* for so long nothing comes, and a station sends all the time: the net is gone */
/* One that has played for so long and breaks off is asked again, a few times. One that ends before that had only a
 * message ("not in your country"). */
#define WORKED_MS 30000
#define TRIES 6
#define FIRST_WAIT_MS 500 /* twice as long each time */
#define PART_TRIES 3

typedef enum { OFF,
			   CONNECTS,
			   FILLS,
			   PLAYS,
			   FAILED } State;

static struct {
	char url[512];
	State state;
	const char* error;

	SoundRing ring;
	bool flows; /* the ring is played; not while it fills */
	int risen;	/* only for who plays it */

	LiveDecoder* decoder;
	int decoded_rate, device_rate;
	NxResampler* resampler;
	NxHttp* http; /* under stop_lock, for Radio_stop shuts it */

	pthread_t thread;
	bool runs, stops;
} radio = {.error = ""};

static RadioWords words;
static pthread_mutex_t words_lock = PTHREAD_MUTEX_INITIALIZER;

static pthread_mutex_t stop_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t stopped;
static pthread_once_t once = PTHREAD_ONCE_INIT;

static void make_once(void) {
	pthread_condattr_t clock;
	pthread_condattr_init(&clock);
	pthread_condattr_setclock(&clock, CLOCK_MONOTONIC);
	pthread_cond_init(&stopped, &clock);
	pthread_condattr_destroy(&clock);
}

static State state_now(void) {
	return __atomic_load_n(&radio.state, __ATOMIC_ACQUIRE);
}

static void set_state(State state) {
	__atomic_store_n(&radio.state, state, __ATOMIC_RELEASE);
}

static bool is_stopping(void) {
	return __atomic_load_n(&radio.stops, __ATOMIC_ACQUIRE);
}

/* Radio_stop ends it at once. */
static void rest(int ms) {
	struct timespec until;
	clock_gettime(CLOCK_MONOTONIC, &until);
	const long long ns = until.tv_nsec + ms * 1000000ll;
	until.tv_sec += ns / 1000000000;
	until.tv_nsec = ns % 1000000000;
	pthread_mutex_lock(&stop_lock);
	while (!radio.stops && pthread_cond_timedwait(&stopped, &stop_lock, &until) == 0) {
	}
	pthread_mutex_unlock(&stop_lock);
}

static bool fail(const char* why) {
	__atomic_store_n(&radio.error, why, __ATOMIC_RELEASE);
	return false;
}

// ------------------------------------------------------------------ what it says

static void copy_words(char* to, size_t size, const char* from) {
	if (from[0])
		snprintf(to, size, "%s", from);
}

/* Another song: its picture is looked for */
static void now_plays(const char* artist, const char* title, bool both) {
	pthread_mutex_lock(&words_lock);
	const RadioWords before = words;
	if (both)
		words.artist[0] = words.title[0] = '\0';
	copy_words(words.artist, sizeof(words.artist), artist);
	copy_words(words.title, sizeof(words.title), title);
	const RadioWords now = words;
	pthread_mutex_unlock(&words_lock);
	if (strcmp(before.artist, now.artist) != 0 || strcmp(before.title, now.title) != 0)
		NetCover_look(now.artist, now.title, 0);
}

static void set_kbps(int kbps) {
	pthread_mutex_lock(&words_lock);
	words.kbps = kbps;
	pthread_mutex_unlock(&words_lock);
}

void Radio_words(RadioWords* now) {
	pthread_mutex_lock(&words_lock);
	*now = words;
	pthread_mutex_unlock(&words_lock);
}

const char* Radio_url(void) {
	return radio.url;
}

const char* Radio_error(void) {
	return __atomic_load_n(&radio.error, __ATOMIC_ACQUIRE);
}

float Radio_ahead(void) {
	const float level = radio.ring.size ? (float)SoundRing_level(&radio.ring) / (float)REFILL : 0;
	return level < 1 ? level : 1;
}

// ------------------------------------------------------------------ from the ring to the ear

/* The sound device's thread. All the frames are the radio's, silent or not: missing ones are taken for a decoder that is
 * too slow, and a slow net is nothing a faster processor helps with. */
static size_t play_ring(int16_t* out, size_t frames) {
	size_t got = 0;
	if (!radio.flows && SoundRing_level(&radio.ring) >= BEGIN) {
		radio.risen = 0;
		__atomic_store_n(&radio.flows, true, __ATOMIC_RELEASE);
	}
	if (radio.flows) {
		got = SoundRing_take(&radio.ring, out, (unsigned)frames);
		if (got < frames)
			__atomic_store_n(&radio.flows, false, __ATOMIC_RELEASE);
	}
	for (size_t i = 0; i < got && radio.risen < RISE; i++, radio.risen++) {
		out[i * 2] = (int16_t)(out[i * 2] * radio.risen / RISE);
		out[i * 2 + 1] = (int16_t)(out[i * 2 + 1] * radio.risen / RISE);
	}
	memset(out + got * 2, 0, (frames - got) * 2 * sizeof(*out));
	return frames;
}

/* It fills until it is played, and again when there is nothing left to play. */
static void follow_ring(void) {
	const bool flows = __atomic_load_n(&radio.flows, __ATOMIC_ACQUIRE);
	State from = flows ? FILLS : PLAYS;
	(void)__atomic_compare_exchange_n(&radio.state, &from, flows ? PLAYS : FILLS, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

/* How long the ring takes to get down there is known: nobody has to look in between. A device that pauses does not empty
 * it, so not for ever. */
static void wait_for_room(void) {
	for (unsigned level; !is_stopping() && (level = SoundRing_level(&radio.ring)) > REFILL;) {
		const int rate = radio.device_rate > 0 ? radio.device_rate : 48000;
		const int ms = (int)((uint64_t)(level - REFILL) * 1000 / (unsigned)rate) + 10;
		rest(ms > 50 ? ms : 50);
	}
}

// ------------------------------------------------------------------ from the decoder to the ring

static void set_rates(int decoded, int device) {
	radio.decoded_rate = decoded;
	radio.device_rate = device;
	NxResampler_free(radio.resampler);
	radio.resampler = decoded != device ? NxResampler_new(decoded, device, 0) : NULL;
}

/* The device may have been opened anew meanwhile for another way out, with another rate: what is in the ring would have
 * the wrong pitch there. */
static void follow_device(void) {
	PlaybackSnapshot now;
	if (PlaybackService_readSnapshot(PlaybackService_global(), &now) && now.output_sample_rate > 0 && now.output_sample_rate != radio.device_rate) {
		set_rates(radio.decoded_rate, now.output_sample_rate);
		SoundRing_drop(&radio.ring);
	}
}

static void put(const int16_t* frames, size_t count) {
	static float in[2048 * 2], out[8192 * 2];
	static int16_t made[8192 * 2];
	if (!radio.resampler) {
		(void)SoundRing_put(&radio.ring, frames, (unsigned)count);
		return;
	}
	while (count > 0) {
		const size_t some = count < 2048 ? count : 2048;
		size_t used = 0;
		for (size_t i = 0; i < some * 2; i++)
			in[i] = frames[i] / 32768.0f;
		const size_t got = NxResampler_process(radio.resampler, in, some, &used, out, 8192, false);
		for (size_t i = 0; i < got * 2; i++)
			made[i] = AudioPcm_s16(out[i] * 32768.0f);
		(void)SoundRing_put(&radio.ring, made, (unsigned)got);
		if (!used && !got)
			break;
		frames += used * 2;
		count -= used;
	}
}

/* Talk is often sent in mono, and some of it in six channels. */
static void put_sound(const LiveSound* sound) {
	int16_t stereo[512 * 2];
	const int16_t* from = sound->samples;
	const int second = sound->channels > 1;
	if (sound->channels == 2) {
		put(from, (size_t)sound->frames);
		return;
	}
	for (int left = sound->frames; left > 0;) {
		const int some = left < 512 ? left : 512;
		for (int i = 0; i < some; i++, from += sound->channels) {
			stereo[i * 2] = from[0];
			stereo[i * 2 + 1] = from[second];
		}
		put(stereo, (size_t)some);
		left -= some;
	}
}

static void play_decoded(void) {
	LiveSound sound;
	while (!is_stopping()) {
		if (SoundRing_level(&radio.ring) > FULL)
			wait_for_room();
		if (is_stopping() || !LiveDecoder_next(radio.decoder, &sound))
			return;
		if (!radio.decoded_rate) { /* now it is known what the device has to be opened with */
			set_rates(sound.rate, Output_rateFor(sound.rate));
			Player_setSampleRate(radio.device_rate);
			Player_resumeAudio();
			set_state(FILLS);
		} else if (sound.rate != radio.decoded_rate)
			set_rates(sound.rate, radio.device_rate);
		follow_device();
		put_sound(&sound);
		follow_ring();
	}
}

static void decode(const uint8_t* bytes, size_t size) {
	for (int took; size > 0 && !is_stopping() && (took = LiveDecoder_feed(radio.decoder, bytes, (int)size)) > 0; bytes += took, size -= (size_t)took)
		play_decoded();
}

/* False: this station cannot be decoded */
static bool open_decoder(LiveKind kind) {
	if (radio.decoder) /* the end of what was before does not go with the beginning of this */
		LiveDecoder_restart(radio.decoder);
	else
		radio.decoder = LiveDecoder_open(kind);
	return radio.decoder || fail(N_("This station cannot be played"));
}

// ------------------------------------------------------------------ a station without an end

/* What the title comes in: after every so many bytes of sound one that says how long it is, in steps of 16 */
typedef struct {
	int every, sound_left;
	uint8_t text[255 * 16];
	size_t length, have;
} Titles;

/* The bytes as they were received; a title may lie across two of these. */
static void hear(Titles* t, const uint8_t* bytes, size_t size) {
	char artist[256], title[256];
	while (size > 0 && !is_stopping()) {
		size_t used = 1;
		if (!t->every) {
			decode(bytes, used = size);
		} else if (t->length) {
			used = size < t->length - t->have ? size : t->length - t->have;
			memcpy(t->text + t->have, bytes, used);
			t->have += used;
			if (t->have == t->length) {
				if (IcyTitle_parse(t->text, t->length, artist, sizeof(artist), title, sizeof(title)))
					now_plays(artist, title, true);
				t->length = 0;
				t->sound_left = t->every;
			}
		} else if (t->sound_left) {
			used = size < (size_t)t->sound_left ? size : (size_t)t->sound_left;
			decode(bytes, used);
			t->sound_left -= (int)used;
		} else {
			t->length = bytes[0] * 16u;
			t->have = 0;
			t->sound_left = t->length ? 0 : t->every; /* nothing new */
		}
		bytes += used;
		size -= used;
	}
}

static NxHttp* ask(const char* url, int* status) {
	const NxHttpRequest request = {.any_server = true, .headers = "Icy-MetaData: 1\r\n", .timeout_ms = 10000, .should_stop = &radio.stops};
	NxHttp* http = NxHttp_open(url, &request, status);
	if (!http && !*status && !is_stopping() && strncmp(url, "https://", 8) == 0) { /* some have only the other one */
		char plain[520];
		snprintf(plain, sizeof(plain), "http://%s", url + 8);
		http = NxHttp_open(plain, &request, status);
	}
	return http;
}

static void set_http(NxHttp* http) {
	pthread_mutex_lock(&stop_lock);
	NxHttp* before = radio.http;
	radio.http = http;
	pthread_mutex_unlock(&stop_lock);
	NxHttp_close(before);
}

/* What it says of itself, in the head of its answer */
static bool take_head(NxHttp* http, int status, Titles* titles) {
	char text[256];
	if (!http)
		return fail(N_("This station does not answer"));
	if (status == 404 || status == 410)
		return fail(N_("This station is off the air"));
	if (status / 100 != 2)
		return fail(N_("Off the air, or not for your country"));
	const char* type = NxHttp_type(http);
	if (strcasestr(type, "text/html"))
		return fail(N_("This address is not a radio station"));
	*titles = (Titles){.every = NxHttp_icy(http, "metaint", text, sizeof(text)) ? atoi(text) : 0};
	titles->every = titles->every > 0 ? titles->every : 0;
	titles->sound_left = titles->every;
	pthread_mutex_lock(&words_lock);
	(void)NxHttp_icy(http, "name", words.name, sizeof(words.name));
	words.kbps = NxHttp_icy(http, "br", text, sizeof(text)) ? atoi(text) : 0;
	pthread_mutex_unlock(&words_lock);
	const bool aac = strcasestr(type, "aac") || strcasestr(type, "mp4") || strcasestr(type, "m4a");
	return open_decoder(aac ? LIVE_AAC : LIVE_MP3);
}

static void listen_once(void) {
	static Titles titles;
	uint8_t bytes[8192];
	int status = 0, got = 0;
	NxHttp* http = ask(radio.url, &status);
	set_http(http);
	if (take_head(http, status, &titles)) {
		NxHttp_settle(http, WAKE_BYTES, SILENCE_MS);
		Player_resumeAudio();
		/* some send more at first than there is room for: the rest waits in the socket */
		while (!is_stopping() && (got = NxHttp_read(http, bytes, sizeof(bytes))) > 0) {
			hear(&titles, bytes, (size_t)got);
			follow_ring();
		}
		(void)fail(got == 0 ? N_("The station has ended the stream") : N_("The connection was lost"));
	}
	set_http(NULL);
}

/* The Wi-Fi of a device that is carried around comes and goes. What is in the ring plays on for ten seconds, and mostly
 * the next connection is there before it is empty. */
static void listen(void) {
	int left = 0, wait_ms = FIRST_WAIT_MS;
	while (!is_stopping()) {
		const uint32_t since = SDL_GetTicks();
		listen_once();
		if (SDL_GetTicks() - since >= WORKED_MS) {
			left = TRIES;
			wait_ms = FIRST_WAIT_MS;
		}
		if (left-- < 1)
			break;
		rest(wait_ms);
		wait_ms *= 2;
	}
}

// ------------------------------------------------------------------ one that comes in pieces

/* The bytes of a piece, at most HLS_PART_BYTES; 0: they cannot be had */
static size_t fetch_part(const char* url, uint8_t* bytes) {
	const NxHttpRequest request = {.any_server = true, .timeout_ms = 15000, .should_stop = &radio.stops};
	for (int i = 1; i <= PART_TRIES && !is_stopping(); i++) {
		int status = 0, got = 0;
		size_t size = 0;
		NxHttp* http = NxHttp_open(url, &request, &status);
		while (http && status / 100 == 2 && size < HLS_PART_BYTES && (got = NxHttp_read(http, bytes + size, HLS_PART_BYTES - size)) > 0)
			size += (size_t)got;
		NxHttp_close(http);
		if (size)
			return size;
		rest(100 * i);
	}
	return 0;
}

static void play_part(const HlsPart* part, uint8_t* bytes, uint8_t* sound, TsSound* ts) {
	char artist[256] = "", title[256] = "";
	size_t size = fetch_part(part->url, bytes);
	if (!size) {
		Log_error("[Radio] a piece is missing: %s\n", part->url);
		return;
	}
	const int kbps = part->seconds > 0 ? (int)((float)size / part->seconds / 125) : 0;
	if (kbps > 0 && kbps < 1000)
		set_kbps(kbps);
	snprintf(artist, sizeof(artist), "%s", part->artist[strspn(part->artist, " ")] ? part->artist : "");
	snprintf(title, sizeof(title), "%s", part->title);
	const size_t tag = Hls_tag(bytes, size, artist, sizeof(artist), title, sizeof(title));
	now_plays(artist, title, false);
	bytes += tag;
	size -= tag;
	if (TsSound_is(bytes, size)) {
		size = TsSound_take(ts, bytes, size, sound, HLS_PART_BYTES);
		bytes = sound;
	}
	LiveDecoder_restart(radio.decoder);
	decode(bytes, size);
}

/* The next one's place in the list; its end: it is not there yet */
static int place_of(const HlsList* list, int next) {
	const int place = next - list->first;
	return place < 0 || place > list->count + 3 /* they are counted anew */ ? 0 : place > list->count ? list->count
																									  : place;
}

/* A piece is decoded into the ring as that empties, so there are some ten seconds left when the next one is asked for. */
static void listen_to_parts(void) {
	HlsList* list = malloc(sizeof(*list));
	uint8_t *bytes = malloc(HLS_PART_BYTES), *sound = malloc(HLS_PART_BYTES);
	TsSound ts = {0};
	int at = 0;
	if (!list || !bytes || !sound)
		(void)fail(N_("Not enough memory"));
	else if (!Hls_fetch(list, radio.url, &radio.stops))
		(void)fail(N_("This station does not answer"));
	else if (list->locked)
		(void)fail(N_("This station is encrypted"));
	else if (!list->count)
		(void)fail(N_("This station sends nothing right now"));
	else if (open_decoder(LIVE_AAC)) {
		Player_resumeAudio();
		while (!is_stopping()) {
			if (at < list->count) {
				play_part(&list->parts[at++], bytes, sound, &ts);
				follow_ring();
				continue;
			}
			if (list->ends)
				break;
			const int next = list->first + list->count;
			char url[HLS_URL];
			snprintf(url, sizeof(url), "%s", list->url);
			at = Hls_fetch(list, url, &radio.stops) ? place_of(list, next) : list->count;
			follow_ring();
			if (at >= list->count) /* half a piece later */
				rest(clamp((int)(list->every * 500), 500, 3000));
		}
		(void)fail(N_("The station has ended the stream"));
	}
	free(list);
	free(bytes);
	free(sound);
}

// ------------------------------------------------------------------ beginning and end

static void* run(void* unused) {
	(void)unused;
	Thread_inBackground();
	(Hls_isList(radio.url) ? listen_to_parts : listen)();
	while (!is_stopping() && __atomic_load_n(&radio.flows, __ATOMIC_ACQUIRE))
		rest(200); /* what has come is still played */
	if (!is_stopping()) {
		set_state(FAILED);
		Player_pauseAudio(); /* an open device costs power */
	}
	return NULL;
}

/* So that the page has something to show at once, and never anything of the station before */
static void tell_service(State state, const RadioWords* now) {
	static const PlaybackState states[] = {PLAYBACK_STATE_STOPPED, PLAYBACK_STATE_LOADING, PLAYBACK_STATE_BUFFERING, PLAYBACK_STATE_PLAYING, PLAYBACK_STATE_ERROR};
	PlaybackService* service = PlaybackService_global();
	if (!service)
		return;
	PlaybackSnapshot s = {.source = PLAYBACK_SOURCE_RADIO, .state = states[state], .live = true, .channels = 2};
	s.display_mode = PlaybackService_isAudioOnly(service) ? PLAYBACK_DISPLAY_AUDIO_ONLY : PLAYBACK_DISPLAY_VISIBLE;
	s.output_route = Output_isUsb() ? PLAYBACK_ROUTE_USB_DAC : Output_isBluetooth() ? PLAYBACK_ROUTE_BLUETOOTH
																					: PLAYBACK_ROUTE_SPEAKER;
	s.capabilities = PLAYBACK_CAP_PLAY_PAUSE | PLAYBACK_CAP_LIVE;
	s.source_pcm_format = s.output_pcm_format = PLAYBACK_PCM_S16;
	s.source_bits_per_sample = s.output_significant_bits = 16;
	s.source_sample_rate = radio.decoded_rate ? radio.decoded_rate : 48000;
	s.output_sample_rate = radio.device_rate ? radio.device_rate : 48000;
	snprintf(s.uri, sizeof(s.uri), "%s", radio.url);
	snprintf(s.stable_id, sizeof(s.stable_id), "%s", radio.url);
	snprintf(s.title, sizeof(s.title), "%s", now->title);
	snprintf(s.secondary_title, sizeof(s.secondary_title), "%s", now->name[0] ? now->name : now->artist);
	PlaybackService_syncLegacy(service, PLAYBACK_SOURCE_RADIO, &s);
}

static struct {
	State state;
	RadioWords words;
} told;

void Radio_tick(void) {
	RadioWords now;
	if (!__atomic_load_n(&radio.runs, __ATOMIC_ACQUIRE))
		return;
	follow_ring();
	Radio_words(&now);
	const State state = state_now();
	if (state == told.state && strcmp(now.title, told.words.title) == 0 && strcmp(now.name, told.words.name) == 0 && strcmp(now.artist, told.words.artist) == 0)
		return;
	told.state = state;
	told.words = now;
	tell_service(state, &now);
}

bool Radio_play(const char* url) {
	pthread_attr_t large;
	Radio_stop();
	pthread_once(&once, make_once);
	Player_pauseAudio();
	Player_setPlaybackProfile(PLAYER_PROFILE_RADIO);
	Player_resetSampleRate();
	if (url != radio.url) /* it is, when a station is played again */
		snprintf(radio.url, sizeof(radio.url), "%s", url);
	if (!radio.ring.sound && !SoundRing_make(&radio.ring, RING))
		return fail(N_("Not enough memory"));
	SoundRing_empty(&radio.ring);
	radio.flows = radio.stops = false;
	(void)fail("");
	pthread_mutex_lock(&words_lock);
	words = (RadioWords){.kbps = 0};
	pthread_mutex_unlock(&words_lock);
	told.state = CONNECTS;
	told.words = (RadioWords){.kbps = 0};
	set_state(CONNECTS);
	tell_service(CONNECTS, &told.words);
	Player_setExternalAudioSource(play_ring);

	pthread_attr_init(&large);
	pthread_attr_setstacksize(&large, 1 << 20); /* TLS and looking up names take a lot of it */
	const bool runs = pthread_create(&radio.thread, &large, run, NULL) == 0;
	pthread_attr_destroy(&large);
	__atomic_store_n(&radio.runs, runs, __ATOMIC_RELEASE);
	if (!runs) {
		Player_clearExternalAudioSource(play_ring);
		set_state(FAILED);
		return fail(N_("Not enough memory"));
	}
	PlaybackService_setActiveSource(PlaybackService_global(), PLAYBACK_SOURCE_RADIO);
	return true;
}

/* Without a thread nothing of the radio's has begun since the last time, and what plays now is somebody else's: leaving
 * the page of the stations must not end that. */
void Radio_stop(void) {
	const RadioWords none = {.kbps = 0};
	if (!radio.runs)
		return;
	Player_clearExternalAudioSource(play_ring); /* before what it plays from goes */
	pthread_mutex_lock(&stop_lock);
	__atomic_store_n(&radio.stops, true, __ATOMIC_RELEASE);
	pthread_cond_broadcast(&stopped);
	if (radio.http)
		NxHttp_shut(radio.http);
	pthread_mutex_unlock(&stop_lock);
	Player_pauseAudio();
	pthread_join(radio.thread, NULL);
	__atomic_store_n(&radio.runs, false, __ATOMIC_RELEASE);

	LiveDecoder_close(radio.decoder);
	radio.decoder = NULL;
	NxResampler_free(radio.resampler);
	radio.resampler = NULL;
	radio.decoded_rate = radio.device_rate = 0;
	NetCover_drop();
	set_state(OFF);
	tell_service(OFF, &none);
	PlaybackService_setActiveSource(PlaybackService_global(), PLAYBACK_SOURCE_NONE);
}

void Radio_free(void) {
	Radio_stop();
	SoundRing_free(&radio.ring);
}
