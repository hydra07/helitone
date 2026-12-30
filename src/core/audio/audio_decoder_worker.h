#ifndef AUDIO_DECODER_WORKER_H
#define AUDIO_DECODER_WORKER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <pthread.h>
#include "nxav/audio_decoder.h"
#include "nxav/audio_engine.h"
#include "nxav/song_join.h"

typedef int (*AudioDecoderWorkerOutputRateFn)(void* userdata);

/* The song after the one that is heard. The worker opens it while it has time, and when the
 * song before it ends it goes on with it in the same PCM: there is nothing between the two, and
 * the device does not notice. All of it is under the control mutex, but for what `decoder` points
 * to: that is the worker's while the state is not FOLLOWER_NONE. */
typedef enum {
	FOLLOWER_NONE,
	FOLLOWER_WANTED, /* `path` is to be opened */
	FOLLOWER_READY,
	FOLLOWER_UNFIT,	 /* it does not open, or cannot go on in the same PCM: it begins by itself */
	FOLLOWER_JOINED, /* it is decoded now, and begins at frame `at` of the PCM */
} AudioFollowerState;

typedef struct {
	AudioFollowerState state;
	char path[512];
	AudioDecoderInfo* decoder; /* where it is opened */
	uint64_t at;
	int length_ms; /* once it is FOLLOWER_READY */
	int start_ms;  /* of it, what is heard there: a song that was mixed into the last one is under way */
	bool begun;	   /* some of it was decoded, and not heard */
} AudioFollower;

typedef struct {
	AudioDecoderInfo* decoder; /* of the song that is heard; under the control mutex */
	AudioFollower* follower;   /* NULL for none, ever */
	const char* path;		   /* of the song that is heard, under the control mutex; NULL: nobody says */
	AudioEngine* engine;
	/* Shared with the control owner: serialize seek target/PCM invalidation
	 * against the producer's final write check. Never used by the callback. */
	pthread_mutex_t* control_mutex;
	volatile bool* running;
	volatile bool* seeking;
	volatile bool* eof;
	volatile bool* failed;
	int64_t* seek_target_frame;
	volatile int* speed_milli;
	volatile int* join; /* a JoinMode (song_join.h); NULL for JOIN_NONE */
	SungFinder sung;	/* NULL: nobody knows */
	/* The ring belongs to AudioEngine and can be sized by the playback
	 * profile.  Keeping the high-water mark here avoids making a long-form
	 * episode obey the music player's small fixed buffer. */
	size_t buffer_capacity_frames;
	bool wide_pcm;
	AudioDecoderWorkerOutputRateFn output_rate;
	void* output_rate_userdata;
} AudioDecoderWorkerContext;

void* AudioDecoderWorker_run(void* userdata);

/* Whether this file gets PCM of 32 bits: what has more than 16 itself, and on a DAC that takes
 * more the decoders that make floats. The shared mixer takes 16 bits anyway. */
bool AudioDecoderWorker_wide(const AudioEngine* engine, const AudioDecoderInfo* decoder);

#endif
