#include "audio_decoder_worker.h"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "platform/platform.h"
#include "settings.h"
#include "playback/playback_service.h"

#define AUDIO_DECODER_WORKER_CHANNELS 2
#define AUDIO_DECODER_WORKER_CHUNK_FRAMES 4096
#define AUDIO_DECODER_WORKER_BUFFER_FRAMES (44100 * 3)

bool AudioDecoderWorker_wide(const AudioEngine* engine, const AudioDecoderInfo* decoder) {
	if (stream_decoder_isFloat(decoder))
		return AudioEngine_isDirectUsb(engine) && AudioEngine_sampleBits(engine) == 32;
	return decoder->source_bits_per_sample > 16 &&
		   (decoder->format == AUDIO_FORMAT_WAV || decoder->format == AUDIO_FORMAT_FLAC);
}

/* Whether the PCM of `next` can follow that of `now` as if they were one file. */
static bool worker_fits(const AudioDecoderWorkerContext* ctx, const AudioDecoderInfo* now,
						const AudioDecoderInfo* next) {
	if ((next->format == AUDIO_FORMAT_WAV || next->format == AUDIO_FORMAT_FLAC) &&
		(next->source_channels < 1 || next->source_channels > AUDIO_DECODER_WORKER_CHANNELS))
		return false;
	return next->source_sample_rate == now->source_sample_rate &&
		   next->source_bits_per_sample == now->source_bits_per_sample &&
		   AudioDecoderWorker_wide(ctx->engine, next) == ctx->wide_pcm &&
		   (!ctx->wide_pcm || stream_decoder_isFloat(next) == stream_decoder_isFloat(now)) &&
		   __atomic_load_n(ctx->speed_milli, __ATOMIC_ACQUIRE) == 1000;
}

/* Opens what comes next, if there is something to open. */
static bool worker_open_follower(AudioDecoderWorkerContext* ctx) {
	AudioFollower* follower = ctx->follower;
	char path[sizeof(follower->path)] = "";
	if (!follower)
		return false;
	pthread_mutex_lock(ctx->control_mutex);
	const bool wanted = follower->state == FOLLOWER_WANTED;
	if (wanted)
		memcpy(path, follower->path, sizeof(path));
	pthread_mutex_unlock(ctx->control_mutex);
	if (!wanted)
		return false;
	stream_decoder_close(follower->decoder); /* what was to come next before */
	const bool fits = stream_decoder_open(follower->decoder, path) == 0 &&
					  worker_fits(ctx, ctx->decoder, follower->decoder);
	if (!fits)
		stream_decoder_close(follower->decoder);
	pthread_mutex_lock(ctx->control_mutex);
	if (follower->state == FOLLOWER_WANTED && strcmp(follower->path, path) == 0) {
		follower->state = fits ? FOLLOWER_READY : FOLLOWER_UNFIT;
		follower->length_ms = fits ? (int)(follower->decoder->total_frames * 1000 / follower->decoder->source_sample_rate) : 0;
		follower->begun = false;
	}
	pthread_mutex_unlock(ctx->control_mutex);
	return true;
}

/* The song has ended: on with the one after it, if that is known by now. */
static bool worker_go_on(AudioDecoderWorkerContext* ctx, AudioDecoderInfo** decoder) {
	AudioFollower* follower = ctx->follower;
	if (!follower)
		return false;
	while (worker_open_follower(ctx)) {}
	pthread_mutex_lock(ctx->control_mutex);
	const bool begun = follower->begun;
	const bool joins = follower->state == FOLLOWER_READY && *decoder == ctx->decoder &&
					   worker_fits(ctx, ctx->decoder, follower->decoder) &&
					   !__atomic_load_n(ctx->seeking, __ATOMIC_ACQUIRE) && __atomic_load_n(ctx->running, __ATOMIC_ACQUIRE);
	if (joins) {
		follower->state = FOLLOWER_JOINED;
		follower->at = AudioEngine_localPcmWritten(ctx->engine);
		follower->start_ms = 0;
		follower->begun = true;
		*decoder = follower->decoder;
		__atomic_store_n(ctx->eof, false, __ATOMIC_RELEASE);
	}
	pthread_mutex_unlock(ctx->control_mutex);
	if (joins && begun)
		stream_decoder_seek(*decoder, 0);
	return joins;
}

/* Of the song that is heard, or of the one that follows it; another may have been chosen while
 * this was decoded. Under the control mutex. */
static bool worker_decodes(const AudioDecoderWorkerContext* ctx, const AudioDecoderInfo* decoder) {
	return decoder == ctx->decoder ||
		   (ctx->follower && ctx->follower->state == FOLLOWER_JOINED && decoder == ctx->follower->decoder);
}

static bool worker_write_pcm(AudioDecoderWorkerContext* ctx, const AudioDecoderInfo* decoder,
							 const void* pcm, size_t frames) {
	size_t written = 0;
	while (written < frames && __atomic_load_n(ctx->running, __ATOMIC_ACQUIRE) &&
		   !__atomic_load_n(ctx->seeking, __ATOMIC_ACQUIRE)) {
		pthread_mutex_lock(ctx->control_mutex);
		/* The control owner may clear PCM after our outer check. Check again
		 * under its lock, or a stale decode chunk can land behind the seek flush. */
		if (!__atomic_load_n(ctx->running, __ATOMIC_ACQUIRE) ||
			__atomic_load_n(ctx->seeking, __ATOMIC_ACQUIRE) || !worker_decodes(ctx, decoder)) {
			pthread_mutex_unlock(ctx->control_mutex);
			break;
		}
		size_t stride = (ctx->wide_pcm ? sizeof(int32_t) : sizeof(int16_t)) * AUDIO_DECODER_WORKER_CHANNELS;
		const void* chunk = (const uint8_t*)pcm + written * stride;
		size_t n = ctx->wide_pcm ? AudioEngine_writeLocalPcm32(ctx->engine, chunk, frames - written) : AudioEngine_writeLocalPcm(ctx->engine, chunk, frames - written);
		pthread_mutex_unlock(ctx->control_mutex);
		if (n == 0) {
			AudioEngine_waitLocalPcmSpace(ctx->engine, 1);
			continue;
		}
		written += n;
	}
	return written == frames && !__atomic_load_n(ctx->seeking, __ATOMIC_ACQUIRE);
}

/* ---- one song into the next (nxav/song_join.h) ----
 *
 * Some time before a song ends the rest of it is decoded at once and kept, and then the beginning of the one that
 * follows. From these the join is planned, and what is heard comes from memory until that is used up, mixed as it is
 * needed; the decoder of the second song stands where it goes on. So nothing is decoded twice. The planning is done in
 * small steps, and only while the ring is full, for in the dark the processor is slow: the sound never waits for it, and
 * what does not get ready in time is left out. */
typedef struct {
	uint8_t *tail, *head;
	size_t tail_frames, tail_fed, head_frames, head_fed;
	double tail_at; /* where in its song the tail begins, seconds */
	JoinMix* mix;	/* of the two, once it is planned */
	size_t mix_fed;
	size_t turn;	 /* of that: from here on it is the second song */
	int64_t turn_at; /* where that is then */
	BeatsEar* ear;	 /* listens to the one, and then to the other */
	Beats* beats;	 /* of both */
	int heard;		 /* 0..2: so many of them were listened to */
	bool has_beat[2];
	JoinPlan plan;
	bool whole, head_whole, compared, goes_on, planned, turned;
	bool over;									  /* not for this song, or not any more */
	char path[sizeof(((AudioFollower*)0)->path)]; /* of the song in `head` */
} Joining;

static void joining_drop(Joining* j) {
	free(j->tail);
	free(j->head);
	SongJoin_close(j->mix);
	BeatsEar_close(j->ear);
	free(j->beats);
	memset(j, 0, sizeof(*j));
}

static size_t worker_stride(const AudioDecoderWorkerContext* ctx) {
	return (ctx->wide_pcm ? sizeof(int32_t) : sizeof(int16_t)) * AUDIO_DECODER_WORKER_CHANNELS;
}

static size_t worker_decode(const AudioDecoderWorkerContext* ctx, AudioDecoderInfo* decoder, void* out, size_t frames) {
	return ctx->wide_pcm ? stream_decoder_read_s32(decoder, out, frames) : stream_decoder_read(decoder, out, frames);
}

/* Some seconds more into memory. True: that was all there is, or all there is room for. */
static bool joining_take(const AudioDecoderWorkerContext* ctx, AudioDecoderInfo* decoder, uint8_t* to, size_t* frames,
						 size_t room, bool* ended) {
	const size_t stride = worker_stride(ctx);
	const size_t until = *frames + (size_t)decoder->source_sample_rate * JOIN_STEP_S;
	while (*frames < room && *frames < until) {
		const size_t left = room - *frames;
		const size_t n = worker_decode(ctx, decoder, to + *frames * stride,
									   left < AUDIO_DECODER_WORKER_CHUNK_FRAMES ? left : AUDIO_DECODER_WORKER_CHUNK_FRAMES);
		if (n == 0) {
			*ended = true;
			return true;
		}
		*frames += n;
	}
	return *frames == room;
}

static bool joining_same_folder(const char* a, const char* b) {
	const char *x = strrchr(a, '/'), *y = strrchr(b, '/');
	return a[0] == '/' && x && y && x - a == y - b && strncmp(a, b, (size_t)(x - a)) == 0;
}

/* What is struck in what was decoded just now of the first song (`side` 0) or of the second one. */
static void joining_listen(Joining* j, int side, JoinMode mode, JoinSound sound, size_t room, int rate) {
	if (mode != JOIN_BEAT || j->heard != side)
		return;
	j->ear = j->ear ? j->ear : BeatsEar_open(rate, room);
	if (j->ear)
		BeatsEar_listen(j->ear, sound);
}

/* All of it was decoded: where are its beats? */
static void joining_hear(Joining* j, int side, JoinMode mode, JoinSound sound, size_t room, int rate) {
	joining_listen(j, side, mode, sound, room, rate); /* most of it was already */
	if (j->ear && !j->beats)
		j->beats = malloc(2 * sizeof(*j->beats));
	j->has_beat[side] = j->ear && j->beats && SongJoin_hear(&j->beats[side], j->ear, sound, side == 0, rate);
	j->heard = side + 1;
	BeatsEar_close(j->ear);
	j->ear = NULL;
}

/* Where the two go together, from all there is to know of them. `first`: the path of the song that is heard. */
static void joining_plan(const AudioDecoderWorkerContext* ctx, Joining* j, const char* first, JoinSound a, JoinSound b, int rate,
						 bool by_beat) {
	SungSpan sung[2][SUNG_MOST];
	const int in_a = ctx->sung ? ctx->sung(first, j->tail_at, j->tail_at + (double)a.frames / rate, sung[0], SUNG_MOST) : 0;
	const int in_b = ctx->sung ? ctx->sung(j->path, 0.0, (double)b.frames / rate, sung[1], SUNG_MOST) : 0;
	const JoinSide x = {a, by_beat && j->has_beat[0] ? &j->beats[0] : NULL, sung[0], in_a},
				   y = {b, by_beat && j->has_beat[1] ? &j->beats[1] : NULL, sung[1], in_b};
	j->plan = SongJoin_plan(&x, &y, j->tail_fed + (size_t)rate * JOIN_READY_MS / 1000, rate);
	static const char* const kinds[] = {"no gap", "a fade", "an echo", "on the beat"};
	Log_info("Join: %s, %d beats, %.1f s from %.1f s before the end, %.1f s into the next one; %.1f and %.1f a minute, sung %d and %d times\n",
			 kinds[j->plan.kind], j->plan.beats, (double)j->plan.length / rate, (double)(a.frames - j->plan.from) / rate, (double)j->plan.skip / rate,
			 x.beats ? (double)x.beats->bpm : 0.0, y.beats ? (double)y.beats->bpm : 0.0, in_a, in_b);
}

/* One step on. False: there is nothing to do now. */
static bool joining_step(AudioDecoderWorkerContext* ctx, Joining* j, AudioDecoderInfo* decoder) {
	AudioFollower* follower = ctx->follower;
	const JoinMode mode = ctx->join ? (JoinMode)__atomic_load_n(ctx->join, __ATOMIC_ACQUIRE) : JOIN_NONE;
	const int rate = decoder->source_sample_rate;
	const size_t stride = worker_stride(ctx), tail_room = (size_t)rate * JOIN_TAIL_S, head_room = (size_t)rate * JOIN_HEAD_S;
	if (!follower || j->over || j->mix)
		return false;
	pthread_mutex_lock(ctx->control_mutex);
	const bool first = decoder == ctx->decoder, wanted = follower->state != FOLLOWER_NONE;
	const bool ready = follower->state == FOLLOWER_READY, begun = follower->begun;
	const bool other = strcmp(j->path, follower->path) != 0;
	char path[sizeof(follower->path)] = "";
	if (ctx->path && j->head_whole)
		snprintf(path, sizeof(path), "%s", ctx->path);
	if (first && ready && j->whole) {
		if (!j->head || !begun || other)
			memcpy(j->path, follower->path, sizeof(j->path));
		follower->begun = true; /* whoever goes on with it otherwise begins at its beginning */
	}
	pthread_mutex_unlock(ctx->control_mutex);
	if (!first)
		return false;

	if (!j->tail) {
		const int64_t left = decoder->total_frames - decoder->current_frame;
		if (mode == JOIN_NONE || !wanted || rate <= 0 || rate > JOIN_RATE_MOST || left <= 0 ||
			decoder->total_frames < (int64_t)rate * JOIN_LEAST_S || left > (int64_t)rate * JOIN_BEGINS_S ||
			__atomic_load_n(ctx->speed_milli, __ATOMIC_ACQUIRE) != 1000)
			return false;
		j->tail = malloc(tail_room * stride);
		j->tail_at = (double)decoder->current_frame / rate;
		j->over = !j->tail;
		return j->tail != NULL;
	}
	if (!j->whole) {
		if (joining_take(ctx, decoder, j->tail, &j->tail_frames, tail_room, &j->whole))
			j->over = !j->whole; /* it is longer than it says: what was taken is played, and all goes on as ever */
		joining_listen(j, 0, mode, (JoinSound){j->tail, j->tail_frames, ctx->wide_pcm}, tail_room, rate);
		return true;
	}
	if (j->heard == 0) {
		joining_hear(j, 0, mode, (JoinSound){j->tail, j->tail_frames, ctx->wide_pcm}, tail_room, rate);
		return true;
	}
	if (!ready)
		return false;
	if (!j->head || !begun || other) {
		free(j->head);
		j->head_frames = 0;
		j->head_whole = j->compared = j->planned = false;
		j->heard = 1; /* the first one is still the same */
		BeatsEar_close(j->ear);
		j->ear = NULL;
		j->head = malloc(head_room * stride);
		j->over = !j->head;
		if (begun)
			stream_decoder_seek(follower->decoder, 0);
		return true;
	}
	bool ended = false;
	if (!j->head_whole) {
		j->head_whole = joining_take(ctx, follower->decoder, j->head, &j->head_frames, head_room, &ended);
		if (j->has_beat[0])
			joining_listen(j, 1, mode, (JoinSound){j->head, j->head_frames, ctx->wide_pcm}, head_room, rate);
		return true;
	}
	const JoinSound a = {j->tail, j->tail_frames, ctx->wide_pcm}, b = {j->head, j->head_frames, ctx->wide_pcm};
	if (!j->planned) {
		if (!j->compared) {
			j->goes_on = joining_same_folder(path, j->path) && SongJoin_goesOn(a, b, rate);
			j->compared = true;
		}
		const bool mixes = mode != JOIN_NONE && !j->goes_on;
		if (mixes && mode == JOIN_BEAT && j->has_beat[0] && j->heard < 2) {
			joining_hear(j, 1, mode, b, head_room, rate);
			return true;
		}
		if (mixes)
			joining_plan(ctx, j, path, a, b, rate, mode == JOIN_BEAT);
		else
			j->plan = (JoinPlan){.from = j->tail_frames};
		j->planned = true;
		return true;
	}
	if (j->plan.from <= j->tail_fed) /* it came too late for that */
		j->plan = (JoinPlan){.from = j->tail_frames};
	j->mix = SongJoin_open(&j->plan, a, b, rate);
	j->mix_fed = j->head_fed = 0;
	j->turn = SongJoin_turn(&j->plan, rate, &j->turn_at);
	if (!j->mix) {
		j->over = true;
		j->path[0] = '\0';
	}
	return true;
}

/* The next PCM out of memory. False: it comes from the decoder, as ever. */
static bool joining_read(AudioDecoderWorkerContext* ctx, Joining* j, AudioDecoderInfo** decoder, void* out, size_t* frames) {
	AudioFollower* follower = ctx->follower;
	const size_t stride = worker_stride(ctx);
	*frames = 0;
	if (!j->tail && !j->mix)
		return false;
	if (j->mix && !j->turned && j->tail_fed < j->plan.from) {
		pthread_mutex_lock(ctx->control_mutex);
		const bool same = follower->state == FOLLOWER_READY && follower->begun && strcmp(follower->path, j->path) == 0;
		pthread_mutex_unlock(ctx->control_mutex);
		if (!same) { /* another one is to follow by now, and there is time */
			SongJoin_close(j->mix);
			j->mix = NULL;
			j->planned = false;
		}
	}
	if (!j->mix && j->tail_fed == j->tail_frames && !j->whole && !j->over)
		(void)joining_step(ctx, j, *decoder);
	const size_t until = j->mix ? j->plan.from : j->tail_frames;
	if (j->tail && j->tail_fed < until) {
		*frames = until - j->tail_fed < AUDIO_DECODER_WORKER_CHUNK_FRAMES ? until - j->tail_fed : AUDIO_DECODER_WORKER_CHUNK_FRAMES;
		memcpy(out, j->tail + j->tail_fed * stride, *frames * stride);
		j->tail_fed += *frames;
		return true;
	}
	if (!j->mix) { /* the song is over, or goes on from its decoder */
		const bool ended = j->whole;
		joining_drop(j);
		j->over = true;
		return ended;
	}
	if (!j->turned && j->mix_fed == j->turn) {
		pthread_mutex_lock(ctx->control_mutex);
		j->turned = follower->state == FOLLOWER_READY && *decoder == ctx->decoder && strcmp(follower->path, j->path) == 0 &&
					!__atomic_load_n(ctx->seeking, __ATOMIC_ACQUIRE) && __atomic_load_n(ctx->running, __ATOMIC_ACQUIRE);
		if (j->turned) {
			follower->state = FOLLOWER_JOINED;
			follower->at = AudioEngine_localPcmWritten(ctx->engine);
			follower->start_ms = (int)(j->turn_at * 1000 / (*decoder)->source_sample_rate);
			follower->begun = true;
			*decoder = follower->decoder;
			__atomic_store_n(ctx->eof, false, __ATOMIC_RELEASE);
		}
		pthread_mutex_unlock(ctx->control_mutex);
		if (!j->turned) { /* too late for another one: this one ends here */
			joining_drop(j);
			j->over = true;
			return true;
		}
	}
	if (j->mix_fed < j->plan.length) {
		const size_t to = j->turned ? j->plan.length : j->turn;
		*frames = SongJoin_read(j->mix, out, to - j->mix_fed < AUDIO_DECODER_WORKER_CHUNK_FRAMES ? to - j->mix_fed : AUDIO_DECODER_WORKER_CHUNK_FRAMES);
		j->mix_fed += *frames;
		return true;
	}
	if (j->tail) { /* only the second song from here on */
		free(j->tail);
		j->tail = NULL;
		j->head_fed = SongJoin_after(j->mix);
	}
	if (j->head_fed < j->head_frames) {
		*frames = j->head_frames - j->head_fed < AUDIO_DECODER_WORKER_CHUNK_FRAMES ? j->head_frames - j->head_fed : AUDIO_DECODER_WORKER_CHUNK_FRAMES;
		memcpy(out, j->head + j->head_fed * stride, *frames * stride);
		j->head_fed += *frames;
		return true;
	}
	joining_drop(j); /* its decoder goes on from here */
	return false;
}

static size_t worker_resample(AudioDecoderWorkerContext* ctx, const void* input,
							  size_t frames, int src_rate, int dst_rate, float speed, void* output,
							  size_t capacity, bool end) {
	return ctx->wide_pcm ? AudioEngine_resampleLocalPcm32(ctx->engine, input, frames,
														  src_rate, dst_rate, speed, output, capacity, end)
						 : AudioEngine_resampleLocalPcm(ctx->engine, input, frames, src_rate,
														dst_rate, speed, output, capacity, end);
}

void* AudioDecoderWorker_run(void* userdata) {
	AudioDecoderWorkerContext* ctx = userdata;
	if (!ctx || !ctx->decoder || !ctx->engine || !ctx->control_mutex || !ctx->running ||
		!ctx->seeking || !ctx->eof || !ctx->failed || !ctx->seek_target_frame ||
		!ctx->speed_milli || !ctx->output_rate)
		return NULL;

	/* Player UI runs on the performance cluster while visible, so a decoder
	 * created from that thread would otherwise inherit the same affinity. Keep
	 * the audio producer on the efficiency cluster in both display modes; this
	 * protects UI headroom when the screen is on and lets screen-off playback
	 * remain a low-power audio-only workload. */
	Thread_inBackground();

	size_t sample_bytes = ctx->wide_pcm ? sizeof(int32_t) : sizeof(int16_t);
	void* decode_buffer = malloc(AUDIO_DECODER_WORKER_CHUNK_FRAMES *
								 sample_bytes * AUDIO_DECODER_WORKER_CHANNELS);
	size_t resample_capacity = AUDIO_DECODER_WORKER_CHUNK_FRAMES * 3;
	/* Native-rate files never allocate SRC output/scratch storage. */
	void* resample_buffer = NULL;
	if (!decode_buffer) {
		free(decode_buffer);
		free(resample_buffer);
		__atomic_store_n(ctx->failed, true, __ATOMIC_RELEASE);
		return NULL;
	}
	size_t buffer_capacity = ctx->buffer_capacity_frames > 0
								 ? ctx->buffer_capacity_frames
								 : AUDIO_DECODER_WORKER_BUFFER_FRAMES;
	/* Decode in bursts: from 40 % of the ring up to 80 %, then sleep until it is
	 * down to 40 % again (1.6 s of music, 4 s of a podcast). Topping it up chunk
	 * by chunk woke the CPU eleven times a second for the same work. */
	size_t high_water = buffer_capacity * 4 / 5, low_water = buffer_capacity * 2 / 5;
	if (high_water == 0)
		high_water = 1;
	bool resampling_started = false, drained = false; /* drained: the resampler was, at an end */
	Joining joining = {0};
	AudioDecoderInfo* decoder = NULL;

	while (__atomic_load_n(ctx->running, __ATOMIC_ACQUIRE)) {
		pthread_mutex_lock(ctx->control_mutex);
		const bool back = decoder && !worker_decodes(ctx, decoder);
		if (back || !decoder)
			decoder = ctx->decoder;
		bool seek = __atomic_load_n(ctx->seeking, __ATOMIC_ACQUIRE);
		int64_t target = seek ? *ctx->seek_target_frame : 0;
		if (seek) {
			__atomic_store_n(ctx->eof, false, __ATOMIC_RELEASE);
			__atomic_store_n(ctx->seeking, false, __ATOMIC_RELEASE);
			AudioEngine_clearLocalPcm(ctx->engine);
		}
		pthread_mutex_unlock(ctx->control_mutex);
		if (back) { /* what it holds is of the song that is not to follow */
			AudioEngine_resetLocalResampler(ctx->engine);
			resampling_started = drained = false;
		}
		if (back || seek)
			joining_drop(&joining);
		if (seek) {
			/* Codec I/O and resampling stay outside the control lock. A newer
			 * seek can supersede this target without racing its 64-bit read. */
			stream_decoder_seek(decoder, target);
			AudioEngine_resetLocalResampler(ctx->engine);
			resampling_started = drained = false;
			__atomic_store_n(ctx->eof, false, __ATOMIC_RELEASE);
		}

		if (AudioEngine_localPcmAvailable(ctx->engine) >= high_water) {
			if (worker_open_follower(ctx) || joining_step(ctx, &joining, decoder))
				continue;
			stream_decoder_lookAhead(decoder);
			AudioEngine_waitLocalPcmSpace(ctx->engine, buffer_capacity - low_water);
			continue;
		}

		size_t decoded;
		if (!joining_read(ctx, &joining, &decoder, decode_buffer, &decoded))
			decoded = worker_decode(ctx, decoder, decode_buffer, AUDIO_DECODER_WORKER_CHUNK_FRAMES);
		int src_rate = decoder->source_sample_rate;
		int dst_rate = ctx->output_rate(ctx->output_rate_userdata);
		float speed = __atomic_load_n(ctx->speed_milli, __ATOMIC_ACQUIRE) / 1000.0f;
		if (src_rate != dst_rate || speed != 1.0f)
			resampling_started = true;
		if (decoded == 0) {
			if (worker_go_on(ctx, &decoder)) {
				joining_drop(&joining);
				/* the resampler does not notice either, unless it was told of the end */
				if (drained) {
					AudioEngine_resetLocalResampler(ctx->engine);
					resampling_started = drained = false;
				}
				continue;
			}
			/* Only a real decoder EOF ends input. Estimated AAC frame counts must
			 * not terminate the converter early. Drain its filter tail completely. */
			bool interrupted = false;
			if (resampling_started) {
				drained = true;
				for (;;) {
					size_t n = worker_resample(ctx, NULL, 0,
											   src_rate, dst_rate, speed, resample_buffer, resample_capacity, true);
					if (AudioEngine_localResamplerFailed(ctx->engine)) {
						__atomic_store_n(ctx->failed, true, __ATOMIC_RELEASE);
						interrupted = true;
						break;
					}
					if (!worker_write_pcm(ctx, decoder, resample_buffer, n)) {
						interrupted = true;
						break;
					}
					if (n == 0)
						break;
				}
			}
			if (__atomic_load_n(ctx->failed, __ATOMIC_ACQUIRE))
				break;
			/* EOF must not overtake a seek that cleared the ring after the last
			 * decode. Publish under the same control lock as that invalidation. */
			pthread_mutex_lock(ctx->control_mutex);
			bool publish_eof = !interrupted &&
							   !__atomic_load_n(ctx->seeking, __ATOMIC_ACQUIRE) &&
							   __atomic_load_n(ctx->running, __ATOMIC_ACQUIRE);
			if (publish_eof)
				__atomic_store_n(ctx->eof, true, __ATOMIC_RELEASE);
			pthread_mutex_unlock(ctx->control_mutex);
			if (!publish_eof)
				continue;
			PlaybackService_setUneventful(PlaybackService_global(), false);
			PlaybackService_noteDecoderWakeup(PlaybackService_global(), 0);
			AudioEngine_waitLocalDecoderEvent(ctx->engine, ctx->seeking);
			continue;
		}
		PlaybackService_noteDecoderWakeup(PlaybackService_global(), decoded);

		if (resampling_started) {
			if (!resample_buffer)
				resample_buffer = malloc(resample_capacity * sample_bytes * AUDIO_DECODER_WORKER_CHANNELS);
			if (!resample_buffer) {
				__atomic_store_n(ctx->failed, true, __ATOMIC_RELEASE);
				break;
			}
			if (src_rate != dst_rate &&
				AudioEngine_prepareLocalResampler(ctx->engine,
												  Settings_get(SET_RESAMPLER)) != 0) {
				__atomic_store_n(ctx->failed, true, __ATOMIC_RELEASE);
				break;
			}
			const void* input = decode_buffer;
			size_t input_frames = decoded;
			do {
				size_t n = worker_resample(ctx, input,
										   input_frames, src_rate, dst_rate, speed, resample_buffer,
										   resample_capacity, false);
				if (AudioEngine_localResamplerFailed(ctx->engine)) {
					__atomic_store_n(ctx->failed, true, __ATOMIC_RELEASE);
					break;
				}
				if (!worker_write_pcm(ctx, decoder, resample_buffer, n) || n == 0)
					break;
				input = NULL;
				input_frames = 0;
			} while (AudioEngine_localResamplerPending(ctx->engine));
			if (__atomic_load_n(ctx->failed, __ATOMIC_ACQUIRE))
				break;
			if (src_rate == dst_rate && speed == 1.0f &&
				!AudioEngine_localResamplerPending(ctx->engine))
				resampling_started = false;
		} else
			(void)worker_write_pcm(ctx, decoder, decode_buffer, decoded);
	}

	joining_drop(&joining);
	free(decode_buffer);
	free(resample_buffer);
	return NULL;
}
