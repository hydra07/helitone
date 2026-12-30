#ifndef PLAYBACK_TYPES_H
#define PLAYBACK_TYPES_H

#include <stdbool.h>
#include <stdint.h>

#include "nxav/audio_format.h"

/*
 * These are value-only contracts.  They deliberately do not include SDL,
 * provider, UI or decoder headers (but the formats' names) so the service can eventually be moved
 * behind IPC without changing the presentation layer.
 */

#define PLAYBACK_STABLE_ID_MAX 192
#define PLAYBACK_URI_MAX 512
#define PLAYBACK_TITLE_MAX 256
#define PLAYBACK_ARTWORK_KEY_MAX 256
#define PLAYBACK_DESCRIPTION_MAX 1024
#define PLAYBACK_OUTPUT_DEVICE_MAX 128

typedef enum {
	PLAYBACK_SOURCE_NONE = 0,
	PLAYBACK_SOURCE_LOCAL,
	PLAYBACK_SOURCE_RADIO,
	PLAYBACK_SOURCE_PODCAST, /* an episode, wherever it is from */
	PLAYBACK_SOURCE_PHONE
} PlaybackSourceType;

typedef enum {
	PLAYBACK_STATE_STOPPED = 0,
	PLAYBACK_STATE_LOADING,
	PLAYBACK_STATE_BUFFERING,
	/* A user-initiated or natural queue transition is still an active playback
	 * session. It must never be interpreted as terminal STOPPED by a UI loop. */
	PLAYBACK_STATE_TRANSITIONING,
	PLAYBACK_STATE_PLAYING,
	PLAYBACK_STATE_PAUSED,
	PLAYBACK_STATE_SEEKING,
	PLAYBACK_STATE_ERROR
} PlaybackState;

typedef enum {
	PLAYBACK_DISPLAY_VISIBLE = 0,
	PLAYBACK_DISPLAY_AUDIO_ONLY
} PlaybackDisplayMode;

typedef enum {
	PLAYBACK_ROUTE_UNKNOWN = 0,
	PLAYBACK_ROUTE_SPEAKER,
	PLAYBACK_ROUTE_BLUETOOTH,
	PLAYBACK_ROUTE_USB_DAC
} PlaybackOutputRoute;

typedef enum {
	PLAYBACK_PCM_UNKNOWN = 0,
	PLAYBACK_PCM_S16,
	PLAYBACK_PCM_S32
} PlaybackPcmFormat;

enum {
	PLAYBACK_CAP_PLAY_PAUSE = 1u << 0,
	PLAYBACK_CAP_SEEK = 1u << 1,
	PLAYBACK_CAP_NEXT = 1u << 2,
	PLAYBACK_CAP_PREVIOUS = 1u << 3,
	PLAYBACK_CAP_SPEED = 1u << 4,
	PLAYBACK_CAP_REPEAT = 1u << 5,
	PLAYBACK_CAP_LIVE = 1u << 6
};

typedef struct {
	PlaybackSourceType source;
	char stable_id[PLAYBACK_STABLE_ID_MAX];
	char uri[PLAYBACK_URI_MAX];
	char title[PLAYBACK_TITLE_MAX];
	char secondary_title[PLAYBACK_TITLE_MAX];
	char album[PLAYBACK_TITLE_MAX];
	char artwork_key[PLAYBACK_ARTWORK_KEY_MAX];
	char description[PLAYBACK_DESCRIPTION_MAX];
	int position_ms; /* where to start */
	int duration_ms;
	int source_sample_rate;
	int source_bits_per_sample;
	int channels;
	uint32_t capabilities;
	bool live;
	bool resumable;
	bool auto_play;
} PlaybackItem;

typedef enum {
	PLAYBACK_CMD_NONE = -1,
	PLAYBACK_CMD_OPEN_SESSION = 0,
	PLAYBACK_CMD_LOAD, /* data.item, submitted by PlaybackService_load */
	PLAYBACK_CMD_PLAY,
	PLAYBACK_CMD_PAUSE,
	PLAYBACK_CMD_TOGGLE_PAUSE,
	PLAYBACK_CMD_SEEK_ABSOLUTE,
	PLAYBACK_CMD_SEEK_RELATIVE,
	PLAYBACK_CMD_SET_SPEED,
	PLAYBACK_CMD_NEXT,
	PLAYBACK_CMD_PREVIOUS,
	PLAYBACK_CMD_STOP,
	PLAYBACK_CMD_SET_DISPLAY_MODE,
	PLAYBACK_CMD_RESCAN_AUDIO_SINK,
	PLAYBACK_CMD_SHUTDOWN
} PlaybackCommandType;

typedef struct {
	PlaybackCommandType type;
	uint64_t request_id;
	uint64_t session_id;
	union {
		PlaybackItem item;
		int position_ms;
		int delta_ms;
		float speed;
		PlaybackDisplayMode display_mode;
	} data;
} PlaybackCommand;

typedef struct {
	uint64_t revision;
	uint64_t session_id;
	uint64_t last_request_id;
	PlaybackSourceType source;
	PlaybackState state;
	PlaybackDisplayMode display_mode;
	PlaybackOutputRoute output_route;
	PlaybackPcmFormat source_pcm_format;
	PlaybackPcmFormat output_pcm_format;
	char output_device_name[PLAYBACK_OUTPUT_DEVICE_MAX];
	char stable_id[PLAYBACK_STABLE_ID_MAX];
	char uri[PLAYBACK_URI_MAX];
	char title[PLAYBACK_TITLE_MAX];
	char secondary_title[PLAYBACK_TITLE_MAX];
	char album[PLAYBACK_TITLE_MAX];
	char artwork_key[PLAYBACK_ARTWORK_KEY_MAX];
	char description[PLAYBACK_DESCRIPTION_MAX];
	int position_ms;
	int duration_ms;
	float speed;
	int queue_index;
	int queue_count;
	AudioFormat source_format; /* as who has opened it says; UNKNOWN: nobody has yet */
	int source_sample_rate;
	int output_sample_rate;
	int source_bits_per_sample;
	int output_significant_bits;
	int channels;
	uint32_t capabilities;
	int error_code;
	bool live;
	bool buffering;
	bool seeking;
	bool resumable;
	/* Queue transitions are acknowledged independently from the audible state.
	 * This prevents a provider's stop/load gap from looking like an app exit. */
	bool command_pending;
	PlaybackCommandType pending_command;
	uint64_t transition_generation;
	uint64_t clock_monotonic_ms;
} PlaybackSnapshot;

/*
 * The clock counts source-time from output frames actually consumed by the
 * audio callback.  Fixed-point speed avoids retroactive position jumps when a
 * long-form player changes speed in the middle of an episode.
 */
typedef struct {
	int source_sample_rate;
	int output_sample_rate;
	uint32_t speed_milli;
	uint64_t source_frames_q32;
	bool running;
} PlaybackClock;

#endif
