#ifndef AUDIO_SOURCE_H
#define AUDIO_SOURCE_H

#include "playback_types.h"

/*
 * Feature/provider adapters implement this contract.  The generic playback
 * core never includes a provider header and never renders provider data.
 * Methods are called by PlaybackService, not by the real-time SDL callback.
 */
typedef struct {
	int source_sample_rate;
	int source_bits_per_sample;
	int channels;
	bool live;
	bool seekable;
} PlaybackSourceStatus;

typedef struct {
	const char* name;
	int (*open)(void* context, const PlaybackItem* item);
	int (*start)(void* context);
	int (*pause)(void* context);
	int (*seek_ms)(void* context, int position_ms);
	int (*next)(void* context);
	int (*previous)(void* context);
	void (*stop)(void* context);
	void (*close)(void* context);
	int (*poll)(void* context, PlaybackSourceStatus* status);
} PlaybackSourceOps;

#endif
