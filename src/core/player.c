#include "player.h"

#include <math.h>
#include <pthread.h>
#include <string.h>
#include <unistd.h>

#include "audio/audio_decoder_worker.h"
#include "nxav/audio_decoder.h"
#include "nxav/audio_engine.h"
#include "nxav/media_tags.h"
#include "nxav/pcm_tap.h"
#include "net_cover.h"
#include "online_song.h"
#include "platform/platform.h"
#include "playback/playback_engine_host.h"
#include "playback/playback_service.h"
#include "settings.h"
#include "sound_out.h"

enum { FINE,
	   NO_DEVICE,
	   NO_DECODER }; /* what the service gets as its error_code */

#define KEEP_DEVICE_MS 1500 /* once a song is over, for one that may come */
#define FADE_MS 20
#define FADE_STOP_MS 25

/* How much is decoded ahead of what is heard, how much of it has to be there before the first sound, and how long that
 * may take. Hours of talk are not to stop for a card that is busy. */
static const struct {
	int seconds, first_ms, wait_ms;
} depths[] = {[PLAYER_PROFILE_MUSIC] = {4, 250, 500}, [PLAYER_PROFILE_RADIO] = {4, 250, 500}, [PLAYER_PROFILE_LONGFORM] = {10, 1800, 1500}};

typedef enum { STOPS,
			   PLAYS,
			   RESTS } State;

/* One thing at a time: `turn` is held for as long as something is done, a device opened or a thread waited for.
 * Whoever only wants to know something takes `glance`, which is never held for long. The sound callback takes neither:
 * what it needs is read and written atomically. */
static pthread_mutex_t turn = PTHREAD_MUTEX_INITIALIZER, glance = PTHREAD_MUTEX_INITIALIZER;

static AudioEngine* engine;
static SungFinder who_sings;
static PlayerPull others; /* the sound of somebody else; atomic */
static PlayerProfile profile;
static float loud = 1.0f;

/* The file. Under `glance`, unless it says something else */
static struct {
	State state; /* written under both; the callback reads it too */
	char path[512], title[256], artist[256], album[256];
	int length_ms, at_ms;
	float speed;
	AudioFormat format;
	AudioDecoderInfo decoders[2], *decoder; /* the one of the two that is heard */
	AudioFollower next;						/* the other one */
} song;

/* The thread that decodes it. All of it atomic but `from` */
static struct {
	pthread_t thread;
	AudioDecoderWorkerContext context;
	bool open; /* there is a file, and what belongs to it */
	bool runs, jumps, read_out, failed;
	int64_t from; /* with `jumps`: where to go on */
	int speed_milli, join;
	bool heard_out; /* the callback has had the last of it */
} stream;

static bool over;		 /* a song came to its end, and nobody has asked yet; atomic */
static int trouble;		 /* FINE, or what is wrong; atomic */
static int told_trouble; /* and what the service knows of it */
static uint64_t told_config;
static bool changes;		 /* one song goes for another: that is no stop */
static uint32_t quiet_since; /* the device gets silence since then; 0: it does not */

static bool opening, ending; /* for Player_givesUpWaiting; atomic */
static int want_stop;

#define get(what) __atomic_load_n(&(what), __ATOMIC_ACQUIRE)
#define set(what, value) __atomic_store_n(&(what), (value), __ATOMIC_RELEASE)

static int out_rate(void) {
	return AudioEngine_sampleRate(engine);
}

static int64_t frame_of(int ms) {
	return (int64_t)ms * song.decoder->source_sample_rate / 1000;
}

static void set_state(State state) {
	pthread_mutex_lock(&glance);
	set(song.state, state);
	pthread_mutex_unlock(&glance);
}

bool Player_givesUpWaiting(void) {
	if (get(ending) || get(stream.jumps))
		return true;
	return get(opening) && (get(want_stop) > 0 || PlaybackService_replacementQueued(PlaybackService_global()));
}

// ------------------------------------------------------------------ what the service is told

static void tell_song(PlaybackSnapshot* s, bool own_names) {
	pthread_mutex_lock(&glance);
	const AudioDecoderInfo* d = song.decoder;
	const int bits = d->source_bits_per_sample > 0 ? d->source_bits_per_sample : 16;
	s->state = song.state == PLAYS ? PLAYBACK_STATE_PLAYING : song.state == RESTS ? PLAYBACK_STATE_PAUSED
																				  : PLAYBACK_STATE_STOPPED;
	s->position_ms = song.at_ms;
	s->speed = song.speed > 0 ? song.speed : 1.0f;
	s->source_sample_rate = d->source_sample_rate > 0 ? d->source_sample_rate : out_rate();
	s->channels = d->source_channels > 0 ? d->source_channels : 2;
	s->source_bits_per_sample = bits;
	s->source_pcm_format = bits > 16 ? PLAYBACK_PCM_S32 : PLAYBACK_PCM_S16;
	if (own_names) {
		PlaybackService_stableIdOfPath(s->stable_id, song.path);
		snprintf(s->uri, sizeof(s->uri), "%s", song.path);
		snprintf(s->title, sizeof(s->title), "%s", song.title);
		snprintf(s->secondary_title, sizeof(s->secondary_title), "%s", song.artist);
		snprintf(s->album, sizeof(s->album), "%s", song.album);
		s->artwork_key[0] = '\0';
	}
	if (own_names || s->duration_ms <= 0) /* an episode is what its feed says, whatever is in its file */
		s->duration_ms = song.length_ms;
	pthread_mutex_unlock(&glance);
	s->output_sample_rate = out_rate();
	s->output_significant_bits = AudioEngine_significantBits(engine);
	s->output_pcm_format = AudioEngine_sampleBits(engine) == 32 ? PLAYBACK_PCM_S32 : PLAYBACK_PCM_S16;
	s->capabilities = PLAYBACK_CAP_PLAY_PAUSE | PLAYBACK_CAP_SEEK | PLAYBACK_CAP_SPEED | PLAYBACK_CAP_NEXT | PLAYBACK_CAP_PREVIOUS;
	s->resumable = true;
}

/* How things are, as the news of `source`; PLAYBACK_SOURCE_LOCAL: of whoever has the player now. */
static void tell_as(PlaybackSourceType source) {
	PlaybackService* service = PlaybackService_global();
	PlaybackSnapshot s = {0};
	if (!service)
		return;
	(void)PlaybackService_readSnapshot(service, &s);
	/* between two songs there is none here, which is nobody's business */
	if (changes && !song.path[0] && song.state == STOPS && (s.command_pending || s.state == PLAYBACK_STATE_TRANSITIONING))
		return;
	if (source == PLAYBACK_SOURCE_LOCAL) {
		const PlaybackSourceType active = PlaybackService_activeSource(service);
		source = active != PLAYBACK_SOURCE_NONE ? active : s.source != PLAYBACK_SOURCE_NONE ? s.source
																							: source;
	}
	if (source != s.source && source != PLAYBACK_SOURCE_LOCAL) { /* it has not said its names yet, and these are another's */
		s.stable_id[0] = s.uri[0] = s.title[0] = s.secondary_title[0] = s.album[0] = s.artwork_key[0] = s.description[0] = '\0';
		s.duration_ms = 0;
	}
	const int error = get(trouble);
	const bool elsewhere = source == PLAYBACK_SOURCE_RADIO || source == PLAYBACK_SOURCE_PHONE;
	if (elsewhere) { /* these say themselves how they are; what is known here is only the device */
		if (!error && s.error_code && s.state == PLAYBACK_STATE_ERROR)
			s.state = PLAYBACK_STATE_BUFFERING;
	} else {
		tell_song(&s, source == PLAYBACK_SOURCE_LOCAL);
		s.display_mode = PlaybackService_isAudioOnly(service) ? PLAYBACK_DISPLAY_AUDIO_ONLY : PLAYBACK_DISPLAY_VISIBLE;
	}
	if (error)
		s.state = PLAYBACK_STATE_ERROR;
	s.source = source;
	s.error_code = error;
	s.output_route = SoundOut_route();
	if (!elsewhere && SoundOut_nameOf(s.output_route)[0])
		snprintf(s.output_device_name, sizeof(s.output_device_name), "%s", SoundOut_nameOf(s.output_route));
	PlaybackService_syncLegacy(service, source, &s);
}

static void tell(void) {
	tell_as(PLAYBACK_SOURCE_LOCAL);
}

// ------------------------------------------------------------------ inside the sound callback

static size_t pull_others(void* data, int16_t* sound, size_t frames) {
	const PlayerPull pull = get(others);
	(void)data;
	return pull ? pull(sound, frames) : 0;
}

/* Nothing is decoded any more that could be heard. True: because that was all of it. */
static bool heard_out(void* data) {
	(void)data;
	const bool last = get(song.state) == PLAYS && get(stream.open) && get(stream.read_out) && !get(stream.jumps);
	if (last)
		set(stream.heard_out, true);
	return last;
}

static void show_others(void* data, const int16_t* sound, size_t frames) {
	(void)data;
	if (frames && !PlaybackService_isAudioOnly(PlaybackService_global()))
		PcmTap_write(sound, frames, out_rate(), SoundOut_waitingBlocks(engine));
}

// ------------------------------------------------------------------ the thread that decodes

/* On from this frame of the file, with `glance` held. What was decoded and not heard is thrown away; the thread writes
 * with `glance` held too, so nothing of it comes after. */
static void decode_from(int64_t frame) {
	stream.from = frame;
	set(stream.jumps, true);
	set(stream.read_out, false);
	if (song.next.state == FOLLOWER_JOINED) /* not yet, after all */
		song.next.state = FOLLOWER_READY;
	AudioEngine_clearLocalPcm(engine);
	set(stream.heard_out, false);
}

/* With `glance` held: the thread went over to the next file by itself, and by now one hears that. */
static bool next_is_heard(void) {
	return song.next.state == FOLLOWER_JOINED && song.state == PLAYS && !get(stream.failed) && AudioEngine_localPcmTaken(engine) >= song.next.at;
}

static int rate_for_thread(void* data) {
	(void)data;
	return out_rate();
}

static void end_thread(void) {
	set(stream.runs, false);
	AudioEngine_stopLocalPcmWaiters(engine);
	set(ending, true); /* it may wait for the net */
	pthread_join(stream.thread, NULL);
	set(ending, false);
	set(stream.jumps, false); /* or the next song would give up at once */
}

static bool begin_thread(size_t room, bool wide) {
	stream.jumps = stream.read_out = stream.failed = stream.heard_out = false;
	set(over, false);
	stream.context = (AudioDecoderWorkerContext){
		.engine = engine,
		.decoder = song.decoder,
		.path = song.path,
		.follower = &song.next,
		.join = &stream.join,
		.sung = who_sings,
		.control_mutex = &glance,
		.running = &stream.runs,
		.seeking = &stream.jumps,
		.seek_target_frame = &stream.from,
		.eof = &stream.read_out,
		.failed = &stream.failed,
		.speed_milli = &stream.speed_milli,
		.buffer_capacity_frames = room,
		.wide_pcm = wide,
		.output_rate = rate_for_thread,
	};
	set(stream.runs, true);
	if (pthread_create(&stream.thread, NULL, AudioDecoderWorker_run, &stream.context) == 0)
		return true;
	set(stream.runs, false);
	Log_error("[Player] no thread to decode with\n");
	return false;
}

/* Some of it, so that it does not stumble right away. False: it cannot be decoded. */
static bool wait_for_sound(int rate) {
	const size_t enough = (size_t)rate * (size_t)depths[profile].first_ms / 1000 + 1;
	for (int waited = 0; waited < depths[profile].wait_ms && AudioEngine_localPcmAvailable(engine) < enough; waited += 10) {
		if (get(stream.read_out) || get(stream.failed))
			break;
		usleep(10 * 1000);
	}
	if (!get(stream.failed))
		return true;
	end_thread();
	Log_error("[Player] the file cannot be decoded\n");
	return false;
}

/* For the file that was opened: the device, room for what is decoded, and the first of it. */
static bool begin_stream(void) {
	const AudioDecoderInfo* d = song.decoder;
	SoundOut_choose(engine, d->source_bits_per_sample, true);
	const bool device = SoundOut_open(engine, SoundOut_rate(engine, d->source_sample_rate));
	set(trouble, device ? FINE : NO_DEVICE);
	if (!device)
		return false;
	const int rate = out_rate() > 0 ? out_rate() : 48000;
	const size_t room = (size_t)rate * (size_t)depths[profile].seconds;
	const bool wide = AudioDecoderWorker_wide(engine, d);
	AudioEngine_setLocalHeadroom(engine, wide && stream_decoder_isFloat(d));
	const bool fine = AudioEngine_initLocalPcmFormat(engine, room, wide ? 32 : 16) == 0 &&
					  (d->source_sample_rate == rate || AudioEngine_prepareLocalResampler(engine, Settings_get(SET_RESAMPLER)) == 0) &&
					  begin_thread(room, wide) && wait_for_sound(rate);
	if (!fine) {
		AudioEngine_freeLocalResampler(engine);
		AudioEngine_freeLocalPcm(engine);
	}
	set(stream.open, fine);
	return fine;
}

// ------------------------------------------------------------------ files

AudioFormat Player_detectFormat(const char* path) {
	return AudioDecoder_detectFormat(path);
}

static void name_song(const char* title, const char* artist, const char* album) {
	snprintf(song.title, sizeof(song.title), "%s", title);
	snprintf(song.artist, sizeof(song.artist), "%s", artist);
	snprintf(song.album, sizeof(song.album), "%s", album);
}

/* With `glance` held: what it is called before anything of it was read */
static void name_by_path(const char* path) {
	char title[256] = "", artist[256] = "";
	snprintf(song.path, sizeof(song.path), "%s", path);
	if (OnlineSong_is(path)) {
		OnlineSong_names(path, title, sizeof(title), artist, sizeof(artist));
	} else {
		const char* slash = strrchr(path, '/');
		snprintf(title, sizeof(title), "%s", slash ? slash + 1 : path);
		char* dot = strrchr(title, '.');
		if (dot)
			*dot = '\0';
	}
	name_song(title, artist, "");
}

/* Its length, and its names out of its tags; the picture comes later (services/covers.h), it can be megabytes. */
static void learn_song(void) {
	const AudioDecoderInfo* d = song.decoder;
	MediaTags tags = {0};
	const bool online = OnlineSong_is(song.path), has = d->title[0] || d->artist[0];
	if (!online && !has)
		(void)MediaTags_read(song.path, MEDIA_TAGS_NAMES, &tags);
	if (has) {
		snprintf(tags.title, sizeof(tags.title), "%s", d->title);
		snprintf(tags.artist, sizeof(tags.artist), "%s", d->artist);
		snprintf(tags.album, sizeof(tags.album), "%s", d->album);
	}
	if (online) /* by now more may be known about it */
		OnlineSong_names(song.path, tags.title, sizeof(tags.title), tags.artist, sizeof(tags.artist));
	pthread_mutex_lock(&glance);
	song.format = d->format;
	song.length_ms = (int)(d->total_frames * 1000 / d->source_sample_rate);
	if (tags.title[0])
		snprintf(song.title, sizeof(song.title), "%s", tags.title);
	snprintf(song.artist, sizeof(song.artist), "%s", tags.artist);
	snprintf(song.album, sizeof(song.album), "%s", online ? "" : tags.album);
	pthread_mutex_unlock(&glance);
}

static bool open_song(const char* path) {
	AudioDecoderInfo* d = song.decoder;
	if (stream_decoder_open(d, path) != 0)
		return false;
	if (d->source_sample_rate > 0 && (!AudioFormat_isLossless(d->format) || d->source_channels == 1 || d->source_channels == 2))
		return true;
	stream_decoder_close(d);
	return false;
}

/* `path` may be what is heard already, because it was expected: then it only becomes the song. */
static bool go_over(const char* path) {
	pthread_mutex_lock(&glance);
	const bool heard = next_is_heard() && strcmp(song.next.path, path) == 0;
	const uint64_t begin = song.next.at;
	const int begin_ms = song.next.start_ms;
	AudioDecoderInfo* old = song.decoder;
	if (heard) {
		song.decoder = stream.context.decoder = song.next.decoder;
		song.next.decoder = old;
		song.next.state = FOLLOWER_NONE;
		song.next.path[0] = '\0';
		name_by_path(path);
		set(over, false);
	}
	pthread_mutex_unlock(&glance);
	if (!heard)
		return false;
	stream_decoder_close(old);
	learn_song();
	NetCover_drop();
	/* Its clock runs from its first frame on. Should the callback take more while that is told, it is told again. */
	for (int i = 0; i < 3; i++) {
		const uint64_t taken = AudioEngine_localPcmTaken(engine);
		pthread_mutex_lock(&glance);
		song.at_ms = begin_ms + (taken > begin ? (int)((taken - begin) * 1000 / (uint64_t)out_rate()) : 0);
		pthread_mutex_unlock(&glance);
		tell();
		if (AudioEngine_localPcmTaken(engine) == taken)
			break;
	}
	return true;
}

// ------------------------------------------------------------------ with `turn` held

/* A pause and a stop know best from the clock of what was heard where the song is. */
static void look_at_clock(void) {
	PlaybackSnapshot s;
	if (!PlaybackService_readSnapshot(PlaybackService_global(), &s) || strcmp(s.uri, song.path) != 0 ||
		(s.state != PLAYBACK_STATE_PLAYING && s.state != PLAYBACK_STATE_PAUSED))
		return;
	pthread_mutex_lock(&glance);
	song.at_ms = s.position_ms;
	pthread_mutex_unlock(&glance);
}

static void rest(void) {
	set_state(RESTS);
	AudioEngine_fadeout(engine, FADE_MS);
	AudioEngine_suspend(engine);
	look_at_clock();
}

/* The device again, as this file wants it. False: `trouble` says why */
static bool ready(void) {
	const int rate = out_rate();
	if (get(stream.failed)) {
		set(trouble, NO_DECODER);
		return false; /* it has to be loaded again */
	}
	SoundOut_choose(engine, song.decoder->source_bits_per_sample, true);
	const bool device = SoundOut_open(engine, SoundOut_rate(engine, song.decoder->source_sample_rate));
	set(trouble, device ? FINE : NO_DEVICE);
	if (device && out_rate() != rate) { /* what is there was made for another one */
		pthread_mutex_lock(&glance);
		decode_from(frame_of(song.at_ms));
		pthread_mutex_unlock(&glance);
	}
	return device;
}

static bool go_on(void) {
	if (!ready())
		return false;
	set_state(PLAYS); /* before the callback asks */
	tell();
	AudioEngine_fadein(engine, FADE_MS);
	AudioEngine_resume(engine);
	return true;
}

static void drop_others(PlayerPull pull) {
	const bool owner = AudioEngine_beginQuiescence(engine);
	if (!pull || get(others) == pull) {
		set(others, NULL);
		AudioEngine_useLocalPcmPull(engine);
	}
	AudioEngine_endQuiescence(engine, owner);
}

static void stop(void) {
	if (song.state == PLAYS)
		AudioEngine_fadeout(engine, FADE_STOP_MS);
	const bool owner = AudioEngine_beginQuiescence(engine);
	if (get(stream.open) && get(stream.runs))
		end_thread();
	set_state(STOPS);
	quiet_since = 0;
	if (changes) {
		AudioEngine_pause(engine); /* open and close make a gap, and a click on some DACs */
	} else {
		AudioEngine_suspend(engine);
		SoundOut_choose(engine, 16, false);
	}
	set(over, false);
	set(stream.heard_out, false);
	set(stream.speed_milli, 1000);
	const bool open = get(stream.open);
	set(stream.open, false);
	pthread_mutex_lock(&glance);
	if (open) {
		stream_decoder_close(song.decoder);
		stream_decoder_close(song.next.decoder);
		song.next.state = FOLLOWER_NONE;
		song.next.path[0] = '\0';
		AudioEngine_freeLocalPcm(engine);
		AudioEngine_freeLocalResampler(engine);
	}
	song.path[0] = '\0';
	name_song("", "", "");
	song.length_ms = song.at_ms = 0;
	song.speed = 1.0f;
	pthread_mutex_unlock(&glance);
	NetCover_drop();
	AudioEngine_endQuiescence(engine, owner);
	tell();
	if (!changes)
		PlaybackService_setActiveSource(PlaybackService_global(), PLAYBACK_SOURCE_NONE);
}

// ------------------------------------------------------------------ what can be asked for

int Player_load(const char* path) {
	return Player_loadAt(path, 0);
}

int Player_loadAt(const char* path, int ms) {
	if (!path || !engine)
		return -1;
	pthread_mutex_lock(&turn);
	quiet_since = 0;
	if (ms <= 0 && go_over(path)) {
		pthread_mutex_unlock(&turn);
		return 0;
	}
	changes = true;
	drop_others(NULL);
	stop();
	pthread_mutex_lock(&glance);
	name_by_path(path);
	pthread_mutex_unlock(&glance);
	set(opening, true);
	bool fine = open_song(path);
	if (fine) {
		learn_song();
		const bool there = ms > 0 && ms < song.length_ms && stream_decoder_seek(song.decoder, frame_of(ms)) == 0;
		pthread_mutex_lock(&glance);
		song.at_ms = there ? ms : 0;
		pthread_mutex_unlock(&glance);
		if (PlaybackService_isTransitioning(PlaybackService_global()))
			tell(); /* its page is there before its sound */
		fine = begin_stream();
		if (!fine)
			stream_decoder_close(song.decoder);
	}
	set(opening, false);
	if (fine)
		tell();
	changes = false;
	if (!fine) {
		Log_error("[Player] cannot be played: %s\n", path);
		AudioEngine_suspend(engine);
		PlaybackService_setActiveSource(PlaybackService_global(), PLAYBACK_SOURCE_NONE);
	}
	pthread_mutex_unlock(&turn);
	return fine ? 0 : -1;
}

int Player_play(void) {
	pthread_mutex_lock(&turn);
	bool fine = get(stream.open) && song.decoder->decoder;
	if (fine && !(song.state == PLAYS && AudioEngine_isPlaying(engine))) { /* one that followed plays already */
		quiet_since = 0;
		if (song.state == STOPS && song.at_ms > 0)
			AudioEngine_beginSilent(engine);
		fine = go_on();
		if (!fine)
			tell();
	}
	pthread_mutex_unlock(&turn);
	return fine ? 0 : -1;
}

void Player_pause(void) {
	pthread_mutex_lock(&turn);
	if (song.state == PLAYS)
		rest();
	tell();
	pthread_mutex_unlock(&turn);
}

void Player_togglePause(void) {
	pthread_mutex_lock(&turn);
	if (song.state == PLAYS)
		rest();
	else if (song.state == RESTS)
		(void)go_on();
	tell();
	pthread_mutex_unlock(&turn);
}

void Player_stop(void) {
	__atomic_add_fetch(&want_stop, 1, __ATOMIC_ACQ_REL); /* a song that is being opened need not be waited for */
	pthread_mutex_lock(&turn);
	__atomic_sub_fetch(&want_stop, 1, __ATOMIC_ACQ_REL);
	stop();
	pthread_mutex_unlock(&turn);
}

void Player_release(void) {
	pthread_mutex_lock(&turn);
	stop();
	AudioEngine_suspend(engine);
	AudioEngine_waitClosed(engine);
	pthread_mutex_unlock(&turn);
}

void Player_seek(int ms) {
	pthread_mutex_lock(&turn);
	pthread_mutex_lock(&glance);
	song.at_ms = clamp(ms, 0, song.length_ms);
	if (get(stream.open)) {
		set(over, false);
		decode_from(frame_of(song.at_ms));
	}
	pthread_mutex_unlock(&glance);
	tell();
	pthread_mutex_unlock(&turn);
}

void Player_setPlaybackSpeed(float times) {
	times = times < 0.5f ? 0.5f : times > 2.0f ? 2.0f
											   : times;
	const int milli = (int)lroundf(times * 1000);
	PlaybackSnapshot s;
	pthread_mutex_lock(&turn);
	pthread_mutex_lock(&glance);
	song.speed = times;
	pthread_mutex_unlock(&glance);
	const bool other = __atomic_exchange_n(&stream.speed_milli, milli, __ATOMIC_ACQ_REL) != milli;
	const bool exact = get(stream.open) && song.format != AUDIO_FORMAT_AAC; /* there a jump is only a guess */
	tell();
	pthread_mutex_unlock(&turn);
	/* Seconds are decoded already, at the old speed: again from what is heard now. */
	if (other && exact && PlaybackService_readSnapshot(PlaybackService_global(), &s) &&
		(s.state == PLAYBACK_STATE_PLAYING || s.state == PLAYBACK_STATE_PAUSED))
		Player_seek(s.position_ms);
}

void Player_setPlaybackProfile(PlayerProfile wanted) {
	pthread_mutex_lock(&turn);
	profile = wanted;
	pthread_mutex_unlock(&turn);
}

void Player_setVolume(float part) {
	pthread_mutex_lock(&turn);
	loud = part < 0 ? 0 : part > 1 ? 1
								   : part;
	SoundOut_level(engine, loud);
	pthread_mutex_unlock(&turn);
}

bool Player_nearEnd(void) {
	return get(stream.open) && get(stream.read_out);
}

bool Player_takeNaturalCompletion(void) {
	return __atomic_exchange_n(&over, false, __ATOMIC_ACQ_REL);
}

// ------------------------------------------------------------------ the next one

void Player_setJoin(int mode) {
	set(stream.join, mode);
}

void Player_setSung(SungFinder sung) {
	who_sings = sung;
}

bool Player_follows(void) {
	pthread_mutex_lock(&glance);
	const bool heard = next_is_heard();
	pthread_mutex_unlock(&glance);
	return heard;
}

int Player_expectedMs(const char* path) {
	pthread_mutex_lock(&glance);
	const int length = song.next.state == FOLLOWER_READY && strcmp(song.next.path, path) == 0 ? song.next.length_ms : 0;
	pthread_mutex_unlock(&glance);
	return length;
}

void Player_expect(const char* path) {
	AudioFollower* next = &song.next;
	pthread_mutex_lock(&turn);
	if (!path || !get(stream.open) || profile != PLAYER_PROFILE_MUSIC || strlen(path) >= sizeof(next->path))
		path = "";
	pthread_mutex_lock(&glance);
	bool other = strcmp(next->path, path) != 0;
	if (other && next->state == FOLLOWER_JOINED) /* some of the one before is decoded already: taken back, if nobody heard it */
		other = AudioEngine_cutLocalPcm(engine, next->at);
	if (other) {
		snprintf(next->path, sizeof(next->path), "%s", path);
		next->state = path[0] ? FOLLOWER_WANTED : FOLLOWER_NONE;
	}
	pthread_mutex_unlock(&glance);
	if (other)
		AudioEngine_wakeLocalDecoder(engine);
	pthread_mutex_unlock(&turn);
}

// ------------------------------------------------------------------ sound of somebody else's

void Player_setExternalAudioSource(PlayerPull pull) {
	pthread_mutex_lock(&turn);
	set(others, pull);
	if (pull)
		AudioEngine_setPull(engine, pull_others, NULL);
	pthread_mutex_unlock(&turn);
}

void Player_clearExternalAudioSource(PlayerPull pull) {
	pthread_mutex_lock(&turn);
	drop_others(pull);
	pthread_mutex_unlock(&turn);
}

void Player_setSampleRate(int rate) {
	if (rate <= 0)
		return;
	pthread_mutex_lock(&turn);
	set(trouble, SoundOut_open(engine, rate) ? FINE : NO_DEVICE);
	pthread_mutex_unlock(&turn);
}

void Player_resetSampleRate(void) {
	pthread_mutex_lock(&turn);
	SoundOut_choose(engine, 16, false);
	const int rate = SoundOut_rate(engine, 0);
	if (AudioEngine_hasDevice(engine))
		set(trouble, SoundOut_open(engine, rate) ? FINE : NO_DEVICE);
	else
		AudioEngine_configureIdle(engine, rate, Settings_get(SET_BUFFER));
	pthread_mutex_unlock(&turn);
}

void Player_resumeAudio(void) {
	pthread_mutex_lock(&turn);
	quiet_since = 0;
	set(trouble, AudioEngine_resume(engine) == 0 ? FINE : NO_DEVICE);
	pthread_mutex_unlock(&turn);
}

void Player_pauseAudio(void) {
	pthread_mutex_lock(&turn);
	quiet_since = 0;
	AudioEngine_suspend(engine);
	pthread_mutex_unlock(&turn);
}

// ------------------------------------------------------------------ the device, now and then

int Player_soundDelayMs(void) {
	return SoundOut_delayMs(engine);
}

uint32_t Player_audioStarvedCallbacks(void) {
	return AudioEngine_starvedCallbacks(engine);
}

/* Headphones came or went. With `turn` held (Output_poll calls it, from below) */
static void on_way_changed(int kind) {
	const bool open = get(stream.open);
	(void)kind;
	SoundOut_level(engine, loud);
	SoundOut_choose(engine, open ? song.decoder->source_bits_per_sample : 16, open);
	if (!AudioEngine_hasDevice(engine))
		return; /* it is opened the right way when it is needed */
	const bool owner = AudioEngine_beginQuiescence(engine);
	const int rate = out_rate();
	if (open)
		look_at_clock();
	const bool device = SoundOut_reopen(engine, SoundOut_rate(engine, open ? song.decoder->source_sample_rate : 0));
	set(trouble, device ? FINE : NO_DEVICE);
	if (device && open) {
		pthread_mutex_lock(&glance);
		if (out_rate() != rate)
			decode_from(frame_of(song.at_ms));
		pthread_mutex_unlock(&glance);
		tell(); /* and the clock counts at the new rate before the callback does */
	}
	AudioEngine_endQuiescence(engine, owner);
}

void Player_share(void) {
	pthread_mutex_lock(&turn);
	SoundOut_share();
	if (AudioEngine_hasDevice(engine) && AudioEngine_isDirectUsb(engine) && !Output_isUsb())
		on_way_changed(Output_kind());
	pthread_mutex_unlock(&turn);
}

void Player_processAudioRouteEvents(void) {
	pthread_mutex_lock(&turn);
	const bool changed = Output_poll();
	const bool stuck = get(stream.open) && get(stream.failed);
	if (AudioEngine_deviceFailed(engine) || (stuck && AudioEngine_hasDevice(engine))) {
		/* silence that says it plays is worse than a pause; A tries the device again */
		AudioEngine_suspend(engine);
		look_at_clock();
		set_state(RESTS);
		set(trouble, stuck ? NO_DECODER : NO_DEVICE);
		tell();
	}
	SoundOut_name(changed);
	SoundOut_level(engine, loud);
	pthread_mutex_unlock(&turn);
}

/* The end of a song, with silence after it or with the next one in its place */
static bool look_for_end(void) {
	bool silence = false;
	pthread_mutex_lock(&glance);
	if (__atomic_exchange_n(&stream.heard_out, false, __ATOMIC_ACQ_REL) && get(stream.open) && song.state == PLAYS) {
		silence = true;
		set(song.state, STOPS);
		song.at_ms = 0;
	}
	if (silence || next_is_heard())
		set(over, true);
	pthread_mutex_unlock(&glance);
	if (silence) {
		AudioEngine_pause(engine);
		quiet_since = SDL_GetTicks() | 1;
	} else if (quiet_since && (int32_t)(SDL_GetTicks() - quiet_since) >= KEEP_DEVICE_MS) {
		quiet_since = 0;
		AudioEngine_suspend(engine);
	}
	return silence;
}

void Player_update(void) {
	PlaybackSnapshot s;
	pthread_mutex_lock(&turn);
	const uint64_t config = AudioEngine_configRevision(engine);
	const int error = get(trouble);
	bool news = config != told_config || error != told_trouble;
	told_config = config;
	told_trouble = error;
	const bool ended = look_for_end();
	news |= ended;
	if (PlaybackService_readSnapshot(PlaybackService_global(), &s)) {
		const bool plays = s.state == PLAYBACK_STATE_PLAYING, rests = s.state == PLAYBACK_STATE_PAUSED;
		if (!ended && (plays || rests)) {
			pthread_mutex_lock(&glance);
			song.at_ms = s.position_ms;
			pthread_mutex_unlock(&glance);
		}
		if (s.source != PLAYBACK_SOURCE_RADIO && s.source != PLAYBACK_SOURCE_PHONE) /* or it does not know how it is here */
			news |= (plays || s.state == PLAYBACK_STATE_TRANSITIONING) != (song.state == PLAYS) || rests != (song.state == RESTS);
		if (news)
			tell_as(s.source != PLAYBACK_SOURCE_NONE ? s.source : PLAYBACK_SOURCE_LOCAL);
	}
	pthread_mutex_unlock(&turn);
}

// ------------------------------------------------------------------ the beginning and the end

static void attach(AudioEngine* to) {
	engine = to;
	AudioEngine_setThreadInit(engine, Thread_inBackground);
	AudioEngine_setRenderedObserver(engine, show_others, NULL);
	AudioEngine_setLocalPcmDrainedObserver(engine, heard_out, NULL);
}

/* No device is opened here: an app that shows a list needs none. */
int Player_init(void) {
	memset(&song, 0, sizeof(song));
	memset(&stream, 0, sizeof(stream));
	song.decoder = &song.decoders[0];
	song.next.decoder = &song.decoders[1];
	song.speed = 1.0f;
	stream.speed_milli = 1000;
	over = changes = false;
	trouble = told_trouble = FINE;
	quiet_since = 0;
	Output_open();
	SoundOut_name(true);
	PlaybackEngineHost_install();
	attach(AudioEngine_create());
	if (!engine || AudioEngine_configureIdle(engine, SoundOut_rate(engine, 0), Settings_get(SET_BUFFER)) != 0) {
		AudioEngine_destroy(engine);
		engine = NULL;
		Output_close();
		return -1;
	}
	SoundOut_level(engine, loud);
	told_config = AudioEngine_configRevision(engine);
	Output_onChange(on_way_changed);
	return 0;
}

void Player_quit(void) {
	pthread_mutex_lock(&turn);
	Output_close();
	drop_others(NULL);
	stop();
	AudioEngine_destroy(engine);
	engine = NULL;
	pthread_mutex_unlock(&turn);
}
