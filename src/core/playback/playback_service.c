
#include "playback_service.h"

#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PLAYBACK_COMMAND_CAPACITY 32
#define PLAYBACK_RESERVED_CRITICAL 4
#define PLAYBACK_SPEED_MIN 0.5f
#define PLAYBACK_SPEED_MAX 2.0f
#define PLAYBACK_MAINTENANCE_VISIBLE_INTERVAL_MS 100
#define PLAYBACK_MAINTENANCE_AUDIO_ONLY_INTERVAL_MS 250
#define PLAYBACK_MAINTENANCE_UNEVENTFUL_INTERVAL_MS 1010 /* the audio route is looked at once a second */
#define PLAYBACK_MAINTENANCE_IDLE_INTERVAL_MS 1000
#define PLAYBACK_STARTUP_INTERPOLATION_MAX_MS 100
#define PLAYBACK_SOURCE_HANDLER_COUNT (PLAYBACK_SOURCE_PHONE + 1)
#define PLAYBACK_FRAME_HISTOGRAM_BUCKETS 129
#define PLAYBACK_REFRESH_BUDGET_MS 17

#ifndef APP_DIAGNOSTICS
#define APP_DIAGNOSTICS 0
#endif

struct PlaybackService {
	pthread_t thread;
	bool thread_started;
	volatile int stop_requested;

	pthread_mutex_t queue_mutex;
	pthread_cond_t queue_cond;
	bool queue_cond_monotonic;
	PlaybackCommand queue[PLAYBACK_COMMAND_CAPACITY];
	size_t queue_head;
	size_t queue_tail;
	size_t queue_count;
	uint64_t next_request_id;
	uint64_t next_session_id;
	PlaybackMaintenanceFn maintenance_callback;
	void* maintenance_context;
	PlaybackMaintenanceFn audio_only_maintenance_callback;
	void* audio_only_maintenance_context;

	pthread_mutex_t snapshot_mutex;
	PlaybackSnapshot snapshot;
	bool output_device_known;
	PlaybackOutputRoute output_device_route;
	char output_device_name[PLAYBACK_OUTPUT_DEVICE_MAX];
	pthread_mutex_t source_mutex;
	struct {
		PlaybackSourceStopFn stop;
		PlaybackSourceActiveFn is_active;
		PlaybackSourceCommandFn command;
		void* context;
	} source_handlers[PLAYBACK_SOURCE_HANDLER_COUNT];
	PlaybackSourceType active_source;
	PlaybackState transition_previous_state;
	PlaybackClock clock;
	volatile uint64_t audio_output_frames;
	volatile int audio_output_rate;
	volatile int audio_base_position_ms;
	volatile int audio_clock_running;
	volatile int display_mode;
	volatile int maintenance_active;
	volatile int uneventful;
	volatile uint32_t published_source_state;
	volatile uint64_t published_revision;
#if APP_DIAGNOSTICS
	PlaybackDiagnostics diagnostics;
	uint64_t ui_frame_histogram[PLAYBACK_FRAME_HISTOGRAM_BUCKETS];
#endif
};

static PlaybackService* global_service;

static uint64_t monotonic_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static float clamp_speed(float speed) {
	if (speed < PLAYBACK_SPEED_MIN)
		return PLAYBACK_SPEED_MIN;
	if (speed > PLAYBACK_SPEED_MAX)
		return PLAYBACK_SPEED_MAX;
	return speed;
}

static int clamp_position_ms(const PlaybackSnapshot* snapshot, int position_ms) {
	if (position_ms < 0)
		return 0;
	if (snapshot && snapshot->duration_ms > 0 && position_ms > snapshot->duration_ms)
		return snapshot->duration_ms;
	return position_ms;
}

void PlaybackClock_init(PlaybackClock* clock, int source_sample_rate,
						int output_sample_rate) {
	if (!clock)
		return;
	memset(clock, 0, sizeof(*clock));
	clock->source_sample_rate = source_sample_rate > 0 ? source_sample_rate : 48000;
	clock->output_sample_rate = output_sample_rate > 0 ? output_sample_rate : 48000;
	clock->speed_milli = 1000;
}

void PlaybackClock_reset(PlaybackClock* clock, int position_ms) {
	if (!clock)
		return;
	if (position_ms < 0)
		position_ms = 0;
	int rate = clock->source_sample_rate > 0 ? clock->source_sample_rate : 48000;
	/* Keep the multiply in 128 bits: multi-hour episodes at 96 kHz
	 * overflow uint64_t before the millisecond-to-frame division. */
	__uint128_t numerator = (__uint128_t)(uint64_t)position_ms *
								(uint64_t)rate
							<< 32;
	clock->source_frames_q32 = (uint64_t)(numerator / 1000u);
}

void PlaybackClock_setSpeed(PlaybackClock* clock, float speed) {
	if (!clock)
		return;
	clock->speed_milli = (uint32_t)lroundf(clamp_speed(speed) * 1000.0f);
}

void PlaybackClock_setRunning(PlaybackClock* clock, bool running) {
	if (clock)
		clock->running = running;
}

void PlaybackClock_addOutputFrames(PlaybackClock* clock, uint64_t output_frames) {
	if (!clock || !clock->running || clock->output_sample_rate <= 0)
		return;
	uint64_t source_rate = (uint64_t)(clock->source_sample_rate > 0 ? clock->source_sample_rate : clock->output_sample_rate);
	uint64_t speed = clock->speed_milli > 0 ? clock->speed_milli : 1000;
	uint64_t denominator = (uint64_t)clock->output_sample_rate * 1000u;
	if (denominator > 0) {
		/* The intermediate needs more than 64 bits at 96 kHz and 2x. */
		__uint128_t numerator = (__uint128_t)output_frames * source_rate * speed;
		clock->source_frames_q32 += (uint64_t)((numerator << 32) / denominator);
	}
}

int PlaybackClock_positionMs(const PlaybackClock* clock) {
	if (!clock)
		return 0;
	int rate = clock->source_sample_rate > 0 ? clock->source_sample_rate : 48000;
	uint64_t frames = clock->source_frames_q32 >> 32;
	uint64_t ms = frames * 1000u / (uint64_t)rate;
	return ms > (uint64_t)INT32_MAX ? INT32_MAX : (int)ms;
}

static bool command_is_coalescible(PlaybackCommandType type) {
	return type == PLAYBACK_CMD_SEEK_ABSOLUTE ||
		   type == PLAYBACK_CMD_SEEK_RELATIVE ||
		   type == PLAYBACK_CMD_SET_SPEED;
}

static bool command_is_critical(PlaybackCommandType type) {
	return type == PLAYBACK_CMD_STOP ||
		   type == PLAYBACK_CMD_OPEN_SESSION ||
		   type == PLAYBACK_CMD_LOAD ||
		   type == PLAYBACK_CMD_SHUTDOWN ||
		   type == PLAYBACK_CMD_NEXT ||
		   type == PLAYBACK_CMD_PREVIOUS;
}

static bool command_is_track_transition(PlaybackCommandType type) {
	return type == PLAYBACK_CMD_NEXT || type == PLAYBACK_CMD_PREVIOUS;
}

static void snapshot_publish(PlaybackService* service) {
	/* Route identity belongs to the shared device, not to source adapters that
	 * reconstruct their snapshots from zero. Never lose the DAC on a title tick. */
	if (service->output_device_known) {
		service->snapshot.output_route = service->output_device_route;
		snprintf(service->snapshot.output_device_name,
				 sizeof(service->snapshot.output_device_name), "%s", service->output_device_name);
	}
	PlaybackState state = service->snapshot.state;
	int active =
		state == PLAYBACK_STATE_PLAYING || state == PLAYBACK_STATE_LOADING ||
		state == PLAYBACK_STATE_BUFFERING || state == PLAYBACK_STATE_SEEKING ||
		state == PLAYBACK_STATE_TRANSITIONING;
	if (__atomic_exchange_n(&service->maintenance_active, active, __ATOMIC_ACQ_REL) != active) {
		/* Providers can publish state outside the command worker. Recalculate an
		 * idle deadline immediately on that edge; ordinary metadata publications
		 * must not keep postponing maintenance. No queue owner takes snapshot_mutex. */
		pthread_mutex_lock(&service->queue_mutex);
		pthread_cond_signal(&service->queue_cond);
		pthread_mutex_unlock(&service->queue_mutex);
	}
	service->snapshot.revision++;
	service->snapshot.clock_monotonic_ms = monotonic_ms();
	uint32_t source_state = ((uint32_t)service->snapshot.source << 8) |
							((uint32_t)service->snapshot.state & 0xFFu);
	__atomic_store_n(&service->published_source_state, source_state, __ATOMIC_RELEASE);
	__atomic_store_n(&service->published_revision, service->snapshot.revision, __ATOMIC_RELEASE);
#if APP_DIAGNOSTICS
	__atomic_add_fetch(&service->diagnostics.snapshot_publications, 1, __ATOMIC_RELAXED);
#endif
}

static void audio_clock_reset(PlaybackService* service, int position_ms,
							  bool running) {
	__atomic_store_n(&service->audio_output_frames, 0, __ATOMIC_RELEASE);
	__atomic_store_n(&service->audio_base_position_ms, position_ms, __ATOMIC_RELEASE);
	__atomic_store_n(&service->audio_clock_running, running ? 1 : 0, __ATOMIC_RELEASE);
}

static int audio_position_ms_locked(const PlaybackService* service) {
	const PlaybackSnapshot* snapshot = &service->snapshot;
	uint64_t output_frames = __atomic_load_n(&service->audio_output_frames,
											 __ATOMIC_ACQUIRE);
	int output_rate = __atomic_load_n(&service->audio_output_rate,
									  __ATOMIC_ACQUIRE);
	int source_rate = snapshot->source_sample_rate > 0 ? snapshot->source_sample_rate : output_rate;
	int base_ms = __atomic_load_n(&service->audio_base_position_ms,
								  __ATOMIC_ACQUIRE);
	if (!__atomic_load_n(&service->audio_clock_running, __ATOMIC_ACQUIRE) ||
		output_rate <= 0 || source_rate <= 0)
		return base_ms > 0 ? base_ms : 0;
	uint64_t speed_milli = (uint64_t)(snapshot->speed > 0.0f ? lroundf(snapshot->speed * 1000.0f) : 1000);
	/* Output frames already express wall-clock time.  Playback speed is
	 * stored in thousandths, so source-rate conversion would count the
	 * sample rate twice here (the pure PlaybackClock handles frame units).
	 */
	__uint128_t numerator = (__uint128_t)output_frames * speed_milli;
	uint64_t delta_ms = (uint64_t)(numerator / (uint64_t)output_rate);
	uint64_t position = (uint64_t)(base_ms > 0 ? base_ms : 0) + delta_ms;
	return position > INT32_MAX ? INT32_MAX : (int)position;
}

static void snapshot_from_item(PlaybackService* service, const PlaybackItem* item) {
	PlaybackSnapshot* snapshot = &service->snapshot;
	/* Opening the next item is part of the audio control plane.  It must not
	 * implicitly wake the presentation plane while the backlight is still off:
	 * auto-next can arrive between two audio-only maintenance ticks.  The
	 * atomic hint is the immediate source of truth; the command path will later
	 * publish the same value into the snapshot. */
	PlaybackDisplayMode display_mode = __atomic_load_n(&service->display_mode,
													   __ATOMIC_ACQUIRE);
	if (display_mode != PLAYBACK_DISPLAY_AUDIO_ONLY)
		display_mode = PLAYBACK_DISPLAY_VISIBLE;
	snapshot->source = item->source;
	snapshot->state = item->auto_play ? PLAYBACK_STATE_PLAYING : PLAYBACK_STATE_LOADING;
	snapshot->display_mode = display_mode;
	__atomic_store_n(&service->display_mode, display_mode, __ATOMIC_RELEASE);
	snapshot->output_route = PLAYBACK_ROUTE_UNKNOWN;
	snapshot->source_pcm_format = item->source_bits_per_sample > 16 ? PLAYBACK_PCM_S32 : PLAYBACK_PCM_S16;
	snapshot->output_pcm_format = PLAYBACK_PCM_UNKNOWN;
	snapshot->session_id = ++service->next_session_id;
	snapshot->stable_id[0] = '\0';
	snapshot->uri[0] = '\0';
	snapshot->title[0] = '\0';
	snapshot->secondary_title[0] = '\0';
	snapshot->album[0] = '\0';
	snapshot->artwork_key[0] = '\0';
	snapshot->description[0] = '\0';
	snprintf(snapshot->stable_id, sizeof(snapshot->stable_id), "%s", item->stable_id);
	snprintf(snapshot->uri, sizeof(snapshot->uri), "%s", item->uri);
	snprintf(snapshot->title, sizeof(snapshot->title), "%s", item->title);
	snprintf(snapshot->secondary_title, sizeof(snapshot->secondary_title), "%s",
			 item->secondary_title);
	snprintf(snapshot->album, sizeof(snapshot->album), "%s", item->album);
	snprintf(snapshot->artwork_key, sizeof(snapshot->artwork_key), "%s",
			 item->artwork_key);
	snprintf(snapshot->description, sizeof(snapshot->description), "%s",
			 item->description);
	snapshot->duration_ms = item->duration_ms;
	snapshot->position_ms = 0;
	snapshot->speed = 1.0f;
	snapshot->queue_index = 0;
	snapshot->queue_count = 1;
	snapshot->source_format = AUDIO_FORMAT_UNKNOWN;
	snapshot->source_sample_rate = item->source_sample_rate;
	snapshot->output_sample_rate = 0;
	snapshot->source_bits_per_sample = item->source_bits_per_sample;
	snapshot->output_significant_bits = 0;
	snapshot->channels = item->channels;
	snapshot->capabilities = item->capabilities;
	snapshot->error_code = 0;
	snapshot->live = item->live;
	snapshot->resumable = item->resumable;
	snapshot->buffering = false;
	snapshot->seeking = false;
	snapshot->command_pending = false;
	snapshot->pending_command = PLAYBACK_CMD_NONE;
	snapshot->transition_generation = 0;
	PlaybackClock_init(&service->clock, item->source_sample_rate, 48000);
	PlaybackClock_setRunning(&service->clock, item->auto_play);
	audio_clock_reset(service, 0, item->auto_play);
}

/* The item takes the snapshot over while its source still has to load it. */
static void begin_load(PlaybackService* service, const PlaybackItem* item) {
	PlaybackSnapshot* snapshot = &service->snapshot;
	const uint64_t generation = snapshot->transition_generation;
	snapshot_from_item(service, item);
	service->transition_previous_state = PLAYBACK_STATE_STOPPED;
	snapshot->state = PLAYBACK_STATE_TRANSITIONING;
	snapshot->buffering = true;
	snapshot->command_pending = true;
	snapshot->pending_command = PLAYBACK_CMD_LOAD;
	snapshot->transition_generation = generation + 1;
	snapshot->position_ms = item->position_ms;
	PlaybackClock_setRunning(&service->clock, false);
	audio_clock_reset(service, item->position_ms, false);
}

static bool process_command(PlaybackService* service, const PlaybackCommand* command) {
	PlaybackSnapshot* snapshot = &service->snapshot;
	if (command->type != PLAYBACK_CMD_OPEN_SESSION && command->type != PLAYBACK_CMD_LOAD &&
		command->type != PLAYBACK_CMD_SHUTDOWN && command->session_id != 0 &&
		command->session_id != snapshot->session_id) {
/* A late button/worker event must never mutate a newer item. */
#if APP_DIAGNOSTICS
		__atomic_add_fetch(&service->diagnostics.commands_rejected, 1, __ATOMIC_RELAXED);
#endif
		return false;
	}
	if (snapshot->state == PLAYBACK_STATE_PLAYING &&
		command->type != PLAYBACK_CMD_OPEN_SESSION)
		snapshot->position_ms = audio_position_ms_locked(service);
	/* A track switch is serialized by the source adapter. While that adapter is
	 * inside its stop/load/play critical section, only another relative track
	 * command or an explicit stop is meaningful. Do not let an A/seek command
	 * mutate the half-loaded replacement. */
	if (snapshot->state == PLAYBACK_STATE_TRANSITIONING &&
		!command_is_track_transition(command->type) &&
		command->type != PLAYBACK_CMD_LOAD &&
		command->type != PLAYBACK_CMD_STOP &&
		command->type != PLAYBACK_CMD_SET_DISPLAY_MODE)
		return false;
	snapshot->last_request_id = command->request_id;
	switch (command->type) {
	case PLAYBACK_CMD_OPEN_SESSION:
		snapshot_from_item(service, &command->data.item);
		break;
	case PLAYBACK_CMD_LOAD:
		/* shown since PlaybackService_load, unless a command in between took over */
		if (snapshot->pending_command != PLAYBACK_CMD_LOAD ||
			strcmp(snapshot->stable_id, command->data.item.stable_id) != 0)
			begin_load(service, &command->data.item);
		break;
	case PLAYBACK_CMD_PLAY:
		snapshot->state = PLAYBACK_STATE_PLAYING;
		snapshot->buffering = false;
		PlaybackClock_setRunning(&service->clock, true);
		/* Resume from the committed logical position. Do not leave the
		 * pre-pause frame counter live or the next read would count the audio
		 * before the pause a second time. */
		audio_clock_reset(service, snapshot->position_ms, true);
		break;
	case PLAYBACK_CMD_PAUSE:
		snapshot->state = PLAYBACK_STATE_PAUSED;
		PlaybackClock_setRunning(&service->clock, false);
		audio_clock_reset(service, snapshot->position_ms, false);
		break;
	case PLAYBACK_CMD_TOGGLE_PAUSE:
		if (snapshot->state == PLAYBACK_STATE_PLAYING) {
			snapshot->state = PLAYBACK_STATE_PAUSED;
			PlaybackClock_setRunning(&service->clock, false);
			audio_clock_reset(service, snapshot->position_ms, false);
		} else if (snapshot->state == PLAYBACK_STATE_PAUSED) {
			snapshot->state = PLAYBACK_STATE_PLAYING;
			PlaybackClock_setRunning(&service->clock, true);
			audio_clock_reset(service, snapshot->position_ms, true);
		}
		break;
	case PLAYBACK_CMD_SEEK_ABSOLUTE: {
		int position_ms = clamp_position_ms(snapshot, command->data.position_ms);
		PlaybackClock_reset(&service->clock, position_ms);
		audio_clock_reset(service, position_ms, false);
		snapshot->position_ms = position_ms;
	}
		snapshot->seeking = true;
		snapshot->state = PLAYBACK_STATE_SEEKING;
		break;
	case PLAYBACK_CMD_SEEK_RELATIVE: {
		int64_t requested = (int64_t)snapshot->position_ms +
							command->data.delta_ms;
		int position_ms = requested < 0 ? 0 : requested > INT32_MAX ? INT32_MAX
																	: (int)requested;
		position_ms = clamp_position_ms(snapshot, position_ms);
		PlaybackClock_reset(&service->clock, position_ms);
		audio_clock_reset(service, position_ms, false);
		snapshot->position_ms = position_ms;
	}
		snapshot->seeking = true;
		snapshot->state = PLAYBACK_STATE_SEEKING;
		break;
	case PLAYBACK_CMD_SET_SPEED:
		if (snapshot->state == PLAYBACK_STATE_PLAYING ||
			snapshot->state == PLAYBACK_STATE_PAUSED)
			snapshot->position_ms = audio_position_ms_locked(service);
		snapshot->speed = clamp_speed(command->data.speed);
		PlaybackClock_setSpeed(&service->clock, snapshot->speed);
		audio_clock_reset(service, snapshot->position_ms,
						  snapshot->state == PLAYBACK_STATE_PLAYING);
		break;
	case PLAYBACK_CMD_SET_DISPLAY_MODE:
		snapshot->display_mode = command->data.display_mode;
		__atomic_store_n(&service->display_mode, command->data.display_mode,
						 __ATOMIC_RELEASE);
		break;
	case PLAYBACK_CMD_STOP:
		snapshot->state = PLAYBACK_STATE_STOPPED;
		snapshot->buffering = false;
		snapshot->seeking = false;
		snapshot->command_pending = false;
		snapshot->pending_command = PLAYBACK_CMD_NONE;
		PlaybackClock_setRunning(&service->clock, false);
		__atomic_store_n(&service->audio_clock_running, 0, __ATOMIC_RELEASE);
		break;
	case PLAYBACK_CMD_NEXT:
	case PLAYBACK_CMD_PREVIOUS:
		/* Relative commands are also the hand-off point for legacy adapters:
		 * an active source can receive NEXT/PREVIOUS while its compatibility
		 * snapshot is between items (or has not published its first item yet).
		 * Keep that command as a source-level pass-through instead of dropping
		 * it or manufacturing a TRANSITIONING snapshot with no source. A live
		 * snapshot gets the serialized transition contract below. */
		if (snapshot->source == PLAYBACK_SOURCE_NONE ||
			snapshot->state == PLAYBACK_STATE_STOPPED ||
			snapshot->state == PLAYBACK_STATE_ERROR)
			break;
		if (snapshot->state == PLAYBACK_STATE_PLAYING)
			snapshot->position_ms = audio_position_ms_locked(service);
		if (!snapshot->command_pending)
			service->transition_previous_state = snapshot->state;
		snapshot->state = PLAYBACK_STATE_TRANSITIONING;
		snapshot->buffering = true;
		snapshot->seeking = false;
		snapshot->command_pending = true;
		snapshot->pending_command = command->type;
		snapshot->transition_generation++;
		PlaybackClock_setRunning(&service->clock, false);
		audio_clock_reset(service, snapshot->position_ms, false);
		break;
	case PLAYBACK_CMD_RESCAN_AUDIO_SINK:
		/* Source/engine adapters execute the accepted command after the
		 * snapshot mutex is released.  This keeps callbacks out of the
		 * service's logical-state critical section. */
		break;
	case PLAYBACK_CMD_SHUTDOWN:
		__atomic_store_n(&service->stop_requested, 1, __ATOMIC_RELEASE);
		break;
	case PLAYBACK_CMD_NONE: /* nobody sends it */
		break;
	}
	snapshot_publish(service);
	return true;
}

static bool queue_pop(PlaybackService* service, PlaybackCommand* out,
					  bool* timed_out) {
	bool have_command = false;
	if (timed_out)
		*timed_out = false;
	pthread_mutex_lock(&service->queue_mutex);
	while (service->queue_count == 0 &&
		   !__atomic_load_n(&service->stop_requested, __ATOMIC_ACQUIRE)) {
		/* Audio output is driven by the real-time callback, not this control
		 * deadline. Once the display is suspended, route/EOF maintenance can
		 * safely run less often and leave the efficiency core asleep between
		 * checks; commands still wake this condition immediately. */
		int interval_ms = PLAYBACK_MAINTENANCE_VISIBLE_INTERVAL_MS;
		if (__atomic_load_n(&service->display_mode, __ATOMIC_ACQUIRE) == PLAYBACK_DISPLAY_AUDIO_ONLY)
			interval_ms = __atomic_load_n(&service->uneventful, __ATOMIC_ACQUIRE)
							  ? PLAYBACK_MAINTENANCE_UNEVENTFUL_INTERVAL_MS
							  : PLAYBACK_MAINTENANCE_AUDIO_ONLY_INTERVAL_MS;
		if (!__atomic_load_n(&service->maintenance_active, __ATOMIC_ACQUIRE))
			interval_ms = PLAYBACK_MAINTENANCE_IDLE_INTERVAL_MS;
		struct timespec deadline;
		/* A wall-clock correction must not stretch or collapse the audio
		 * maintenance sleep when the monotonic condition-clock attribute is
		 * available. Keep a matching fallback for older host libcs. */
		clock_gettime(service->queue_cond_monotonic ? CLOCK_MONOTONIC : CLOCK_REALTIME, &deadline);
		deadline.tv_sec += interval_ms / 1000;
		deadline.tv_nsec += interval_ms % 1000 * 1000000L;
		if (deadline.tv_nsec >= 1000000000L) {
			deadline.tv_sec++;
			deadline.tv_nsec -= 1000000000L;
		}
		int rc = pthread_cond_timedwait(&service->queue_cond,
										&service->queue_mutex, &deadline);
		if (rc == ETIMEDOUT && service->queue_count == 0) {
			if (timed_out)
				*timed_out = true;
			break;
		}
	}
	if (service->queue_count > 0) {
		*out = service->queue[service->queue_head];
		service->queue_head = (service->queue_head + 1) % PLAYBACK_COMMAND_CAPACITY;
		service->queue_count--;
		have_command = true;
	}
	pthread_mutex_unlock(&service->queue_mutex);
	return have_command;
}

static void run_maintenance(PlaybackService* service) {
	if (!service || __atomic_load_n(&service->stop_requested, __ATOMIC_ACQUIRE))
		return;
	PlaybackMaintenanceFn callback;
	void* context;
	pthread_mutex_lock(&service->queue_mutex);
	bool audio_only = __atomic_load_n(&service->display_mode,
									  __ATOMIC_ACQUIRE) == PLAYBACK_DISPLAY_AUDIO_ONLY;
	callback = audio_only ? service->audio_only_maintenance_callback : service->maintenance_callback;
	context = audio_only ? service->audio_only_maintenance_context : service->maintenance_context;
	/* Preserve the old API behavior for embedders that have not registered the
	 * dedicated hook yet. The app registers both callbacks during startup. */
	if (!callback && audio_only) {
		callback = service->maintenance_callback;
		context = service->maintenance_context;
	}
	pthread_mutex_unlock(&service->queue_mutex);
	if (callback && !__atomic_load_n(&service->stop_requested, __ATOMIC_ACQUIRE)) {
#if APP_DIAGNOSTICS
		if (audio_only)
			__atomic_add_fetch(&service->diagnostics.maintenance_calls_audio_only,
							   1, __ATOMIC_RELAXED);
		else
			__atomic_add_fetch(&service->diagnostics.maintenance_calls_visible,
							   1, __ATOMIC_RELAXED);
#endif
		callback(context);
	}
}

static void dispatch_source_command(PlaybackService* service,
									const PlaybackCommand* command,
									PlaybackSourceType source) {
	if (!service || !command ||
		(command->type == PLAYBACK_CMD_OPEN_SESSION ||
		 command->type == PLAYBACK_CMD_SET_DISPLAY_MODE ||
		 command->type == PLAYBACK_CMD_RESCAN_AUDIO_SINK ||
		 command->type == PLAYBACK_CMD_SHUTDOWN) ||
		source <= PLAYBACK_SOURCE_NONE || source >= PLAYBACK_SOURCE_HANDLER_COUNT)
		return;
	pthread_mutex_lock(&service->source_mutex);
	PlaybackSourceCommandFn handler = service->source_handlers[source].command;
	void* context = service->source_handlers[source].context;
	pthread_mutex_unlock(&service->source_mutex);
	if (handler)
		handler(command, context);
}

static void* service_thread_main(void* arg) {
	PlaybackService* service = arg;
	for (;;) {
		PlaybackCommand command;
		bool timed_out = false;
		if (!queue_pop(service, &command, &timed_out)) {
			if (timed_out) {
				run_maintenance(service);
				continue;
			}
			break;
		}
		pthread_mutex_lock(&service->snapshot_mutex);
#if APP_DIAGNOSTICS
		__atomic_add_fetch(&service->diagnostics.service_wakeups, 1, __ATOMIC_RELAXED);
		__atomic_add_fetch(&service->diagnostics.commands_processed, 1, __ATOMIC_RELAXED);
#endif
		PlaybackSourceType snapshot_source = service->snapshot.source;
		bool applied = process_command(service, &command);
		bool done = __atomic_load_n(&service->stop_requested, __ATOMIC_ACQUIRE) != 0;
		pthread_mutex_unlock(&service->snapshot_mutex);
		PlaybackSourceType source = command.type == PLAYBACK_CMD_LOAD ? command.data.item.source : PlaybackService_activeSource(service);
		if (source == PLAYBACK_SOURCE_NONE)
			source = snapshot_source;
		if (applied && !done)
			dispatch_source_command(service, &command, source);
		if (done)
			break;
	}
	return NULL;
}

PlaybackService* PlaybackService_create(void) {
	PlaybackService* service = calloc(1, sizeof(*service));
	if (!service)
		return NULL;
	bool queue_mutex_ok = pthread_mutex_init(&service->queue_mutex, NULL) == 0;
	pthread_condattr_t queue_cond_attr;
	bool queue_cond_attr_ok = pthread_condattr_init(&queue_cond_attr) == 0;
	if (queue_cond_attr_ok &&
		pthread_condattr_setclock(&queue_cond_attr, CLOCK_MONOTONIC) != 0) {
		pthread_condattr_destroy(&queue_cond_attr);
		queue_cond_attr_ok = false;
	}
	bool queue_cond_ok = queue_mutex_ok && pthread_cond_init(&service->queue_cond,
															 queue_cond_attr_ok ? &queue_cond_attr : NULL) == 0;
	service->queue_cond_monotonic = queue_cond_attr_ok && queue_cond_ok;
	if (queue_cond_attr_ok)
		pthread_condattr_destroy(&queue_cond_attr);
	bool snapshot_mutex_ok = queue_cond_ok &&
							 pthread_mutex_init(&service->snapshot_mutex, NULL) == 0;
	bool source_mutex_ok = snapshot_mutex_ok &&
						   pthread_mutex_init(&service->source_mutex, NULL) == 0;
	if (!queue_mutex_ok || !queue_cond_ok || !snapshot_mutex_ok || !source_mutex_ok) {
		if (source_mutex_ok)
			pthread_mutex_destroy(&service->source_mutex);
		if (snapshot_mutex_ok)
			pthread_mutex_destroy(&service->snapshot_mutex);
		if (queue_cond_ok)
			pthread_cond_destroy(&service->queue_cond);
		if (queue_mutex_ok)
			pthread_mutex_destroy(&service->queue_mutex);
		free(service);
		return NULL;
	}
	PlaybackClock_init(&service->clock, 48000, 48000);
	service->snapshot.state = PLAYBACK_STATE_STOPPED;
	service->snapshot.source = PLAYBACK_SOURCE_NONE;
	service->snapshot.command_pending = false;
	service->snapshot.pending_command = PLAYBACK_CMD_NONE;
	service->snapshot.transition_generation = 0;
	service->snapshot.display_mode = PLAYBACK_DISPLAY_VISIBLE;
	__atomic_store_n(&service->display_mode, PLAYBACK_DISPLAY_VISIBLE,
					 __ATOMIC_RELEASE);
	service->snapshot.speed = 1.0f;
	service->active_source = PLAYBACK_SOURCE_NONE;
	service->transition_previous_state = PLAYBACK_STATE_STOPPED;
	__atomic_store_n(&service->published_source_state,
					 ((uint32_t)PLAYBACK_SOURCE_NONE << 8) |
						 ((uint32_t)PLAYBACK_STATE_STOPPED & 0xFFu),
					 __ATOMIC_RELEASE);
	__atomic_store_n(&service->published_revision, 0, __ATOMIC_RELEASE);
	service->next_request_id = 1;
	service->next_session_id = 0;
	return service;
}

int PlaybackService_start(PlaybackService* service) {
	if (!service || service->thread_started)
		return service ? 0 : -1;
	if (pthread_create(&service->thread, NULL, service_thread_main, service) != 0)
		return -1;
	service->thread_started = true;
	return 0;
}

void PlaybackService_stop(PlaybackService* service) {
	if (!service)
		return;
	pthread_mutex_lock(&service->queue_mutex);
	__atomic_store_n(&service->stop_requested, 1, __ATOMIC_RELEASE);
	pthread_cond_broadcast(&service->queue_cond);
	pthread_mutex_unlock(&service->queue_mutex);
	if (service->thread_started) {
		pthread_join(service->thread, NULL);
		service->thread_started = false;
	}
}

void PlaybackService_destroy(PlaybackService* service) {
	if (!service)
		return;
	PlaybackService_stop(service);
	pthread_mutex_destroy(&service->queue_mutex);
	pthread_cond_destroy(&service->queue_cond);
	pthread_mutex_destroy(&service->snapshot_mutex);
	pthread_mutex_destroy(&service->source_mutex);
	free(service);
}

void PlaybackService_setMaintenanceCallback(PlaybackService* service,
											PlaybackMaintenanceFn callback,
											void* context) {
	if (!service)
		return;
	pthread_mutex_lock(&service->queue_mutex);
	service->maintenance_callback = callback;
	service->maintenance_context = context;
	pthread_cond_signal(&service->queue_cond);
	pthread_mutex_unlock(&service->queue_mutex);
}

void PlaybackService_setAudioOnlyMaintenanceCallback(PlaybackService* service,
													 PlaybackMaintenanceFn callback,
													 void* context) {
	if (!service)
		return;
	pthread_mutex_lock(&service->queue_mutex);
	service->audio_only_maintenance_callback = callback;
	service->audio_only_maintenance_context = context;
	pthread_cond_signal(&service->queue_cond);
	pthread_mutex_unlock(&service->queue_mutex);
}

void PlaybackService_setUneventful(PlaybackService* service, bool uneventful) {
	if (!service || __atomic_exchange_n(&service->uneventful, uneventful ? 1 : 0, __ATOMIC_ACQ_REL) == (uneventful ? 1 : 0) ||
		uneventful)
		return;
	/* it may be in the middle of a long wait: a new one begins, and a shorter one */
	pthread_mutex_lock(&service->queue_mutex);
	pthread_cond_signal(&service->queue_cond);
	pthread_mutex_unlock(&service->queue_mutex);
}

static bool playback_source_valid(PlaybackSourceType source) {
	return source >= PLAYBACK_SOURCE_NONE &&
		   source < PLAYBACK_SOURCE_HANDLER_COUNT;
}

static bool playback_snapshot_is_live(const PlaybackSnapshot* snapshot) {
	return snapshot && snapshot->source != PLAYBACK_SOURCE_NONE &&
		   snapshot->state != PLAYBACK_STATE_STOPPED &&
		   snapshot->state != PLAYBACK_STATE_ERROR;
}

bool PlaybackService_registerSourceHandler(PlaybackService* service,
										   PlaybackSourceType source,
										   PlaybackSourceStopFn stop,
										   PlaybackSourceActiveFn is_active,
										   PlaybackSourceCommandFn command,
										   void* context) {
	if (!service || !playback_source_valid(source) ||
		source == PLAYBACK_SOURCE_NONE)
		return false;
	pthread_mutex_lock(&service->source_mutex);
	service->source_handlers[source].stop = stop;
	service->source_handlers[source].is_active = is_active;
	service->source_handlers[source].command = command;
	service->source_handlers[source].context = context;
	pthread_mutex_unlock(&service->source_mutex);
	return true;
}

void PlaybackService_setActiveSource(PlaybackService* service,
									 PlaybackSourceType source) {
	if (!service || !playback_source_valid(source))
		return;
	pthread_mutex_lock(&service->source_mutex);
	service->active_source = source;
	pthread_mutex_unlock(&service->source_mutex);
}

PlaybackSourceType PlaybackService_activeSource(PlaybackService* service) {
	if (!service)
		return PLAYBACK_SOURCE_NONE;
	pthread_mutex_lock(&service->source_mutex);
	PlaybackSourceType source = service->active_source;
	pthread_mutex_unlock(&service->source_mutex);
	/* The source slot is the fast ownership path, but a legacy adapter may
	 * publish a live snapshot before it has registered/reclaimed that slot. Do
	 * not lose Now Playing routing merely because the presentation module is not
	 * currently attached. */
	if (source == PLAYBACK_SOURCE_NONE) {
		uint32_t ss = __atomic_load_n(&service->published_source_state,
									  __ATOMIC_ACQUIRE);
		PlaybackSourceType pub_source = (PlaybackSourceType)(ss >> 8);
		PlaybackState pub_state = (PlaybackState)(ss & 0xFFu);
		if (pub_source != PLAYBACK_SOURCE_NONE &&
			pub_state != PLAYBACK_STATE_STOPPED &&
			pub_state != PLAYBACK_STATE_ERROR)
			source = pub_source;
	}
	return source;
}

bool PlaybackService_isPlaying(PlaybackService* service) {
	if (!service)
		return false;
	pthread_mutex_lock(&service->source_mutex);
	PlaybackSourceType source = service->active_source;
	PlaybackSourceActiveFn is_active =
		(source > PLAYBACK_SOURCE_NONE && source < PLAYBACK_SOURCE_HANDLER_COUNT)
			? service->source_handlers[source].is_active
			: NULL;
	void* context =
		(source > PLAYBACK_SOURCE_NONE && source < PLAYBACK_SOURCE_HANDLER_COUNT)
			? service->source_handlers[source].context
			: NULL;
	pthread_mutex_unlock(&service->source_mutex);

	/* A feature can publish its compatibility snapshot before the presentation
	 * module reclaims the source slot (and it can clear that slot while the
	 * source callback is still finishing). Read the atomically published
	 * source/state pair without acquiring snapshot_mutex on hot paths. */
	uint32_t ss = __atomic_load_n(&service->published_source_state,
								  __ATOMIC_ACQUIRE);
	PlaybackSourceType pub_source = (PlaybackSourceType)(ss >> 8);
	PlaybackState pub_state = (PlaybackState)(ss & 0xFFu);
	bool live = pub_source != PLAYBACK_SOURCE_NONE &&
				pub_state != PLAYBACK_STATE_STOPPED &&
				pub_state != PLAYBACK_STATE_ERROR;
	if (source == PLAYBACK_SOURCE_NONE)
		return live;
	if (is_active && is_active(context))
		return true;
	return live && pub_source == source;
}

/* Loads and skips that nobody has started on: they would bring a stopped source back. */
static void drop_queued_tracks(PlaybackService* service) {
	pthread_mutex_lock(&service->queue_mutex);
	size_t kept = 0;
	for (size_t i = 0; i < service->queue_count; i++) {
		const PlaybackCommand* command =
			&service->queue[(service->queue_head + i) % PLAYBACK_COMMAND_CAPACITY];
		if (command->type == PLAYBACK_CMD_LOAD || command_is_track_transition(command->type))
			continue;
		if (kept != i)
			service->queue[(service->queue_head + kept) % PLAYBACK_COMMAND_CAPACITY] = *command;
		kept++;
	}
	service->queue_count = kept;
	service->queue_tail = (service->queue_head + kept) % PLAYBACK_COMMAND_CAPACITY;
	pthread_mutex_unlock(&service->queue_mutex);
}

void PlaybackService_stopActive(PlaybackService* service) {
	if (!service)
		return;
	/* Resolve the same snapshot fallback used by activeSource(). Without this,
	 * a source that is audible but temporarily detached from its UI module could
	 * survive a menu-level Stop Playback action. */
	PlaybackSourceType source = PlaybackService_activeSource(service);
	pthread_mutex_lock(&service->source_mutex);
	/* Prefer the current explicit slot if it appeared while the snapshot was
	 * being read. The source mutex is intentionally not held while invoking the
	 * feature callback. */
	if (service->active_source != PLAYBACK_SOURCE_NONE)
		source = service->active_source;
	PlaybackSourceStopFn stop =
		(source > PLAYBACK_SOURCE_NONE && source < PLAYBACK_SOURCE_HANDLER_COUNT)
			? service->source_handlers[source].stop
			: NULL;
	void* context =
		(source > PLAYBACK_SOURCE_NONE && source < PLAYBACK_SOURCE_HANDLER_COUNT)
			? service->source_handlers[source].context
			: NULL;
	service->active_source = PLAYBACK_SOURCE_NONE;
	pthread_mutex_unlock(&service->source_mutex);
	drop_queued_tracks(service);
	if (stop)
		stop(context);
	/* A load that was only shown so far will not come. */
	PlaybackService_completeTransition(service, source, false, 0);
}

bool PlaybackService_beginTransition(PlaybackService* service,
									 PlaybackSourceType source,
									 PlaybackCommandType command) {
	if (!service || source == PLAYBACK_SOURCE_NONE ||
		!command_is_track_transition(command))
		return false;
	pthread_mutex_lock(&service->snapshot_mutex);
	PlaybackSnapshot* snapshot = &service->snapshot;
	if (snapshot->source != source || snapshot->state == PLAYBACK_STATE_ERROR) {
		pthread_mutex_unlock(&service->snapshot_mutex);
		return false;
	}
	if (snapshot->state == PLAYBACK_STATE_PLAYING)
		snapshot->position_ms = audio_position_ms_locked(service);
	if (!snapshot->command_pending)
		service->transition_previous_state = snapshot->state;
	snapshot->state = PLAYBACK_STATE_TRANSITIONING;
	snapshot->buffering = true;
	snapshot->seeking = false;
	snapshot->command_pending = true;
	snapshot->pending_command = command;
	snapshot->transition_generation++;
	PlaybackClock_setRunning(&service->clock, false);
	audio_clock_reset(service, snapshot->position_ms, false);
	snapshot_publish(service);
	pthread_mutex_unlock(&service->snapshot_mutex);
	return true;
}

void PlaybackService_completeTransition(PlaybackService* service,
										PlaybackSourceType source,
										bool success, int error_code) {
	if (!service)
		return;
	pthread_mutex_lock(&service->snapshot_mutex);
	PlaybackSnapshot* snapshot = &service->snapshot;
	if (snapshot->source != source || !snapshot->command_pending) {
		pthread_mutex_unlock(&service->snapshot_mutex);
		return;
	}
	snapshot->command_pending = false;
	snapshot->pending_command = PLAYBACK_CMD_NONE;
	snapshot->buffering = false;
	snapshot->seeking = false;
	if (success) {
		/* A well-behaved adapter normally publishes PLAYING through
		 * PlaybackService_syncLegacy. Keep this fallback so a source that only
		 * acknowledges the transition cannot leave the UI in a permanent spinner. */
		if (snapshot->state == PLAYBACK_STATE_TRANSITIONING)
			snapshot->state = PLAYBACK_STATE_PLAYING;
		snapshot->error_code = 0;
		PlaybackClock_setRunning(&service->clock, true);
		audio_clock_reset(service, snapshot->position_ms, true);
	} else {
		snapshot->state = error_code ? PLAYBACK_STATE_ERROR : PLAYBACK_STATE_STOPPED;
		snapshot->error_code = error_code;
		PlaybackClock_setRunning(&service->clock, false);
		audio_clock_reset(service, snapshot->position_ms, false);
	}
	snapshot_publish(service);
	pthread_mutex_unlock(&service->snapshot_mutex);
}

bool PlaybackService_load(PlaybackService* service, const PlaybackItem* item) {
	if (!service || !service->thread_started || !item || !item->stable_id[0])
		return false;
	PlaybackCommand command;
	memset(&command, 0, sizeof(command));
	command.type = PLAYBACK_CMD_LOAD;
	command.data.item = *item;
	pthread_mutex_lock(&service->snapshot_mutex);
	begin_load(service, item);
	snapshot_publish(service);
	pthread_mutex_unlock(&service->snapshot_mutex);
	if (PlaybackService_submit(service, &command) != 0)
		return true;
	PlaybackService_completeTransition(service, item->source, false, 0);
	return false;
}

void PlaybackService_stableIdOfPath(char out[PLAYBACK_STABLE_ID_MAX], const char* path) {
	const size_t length = strlen(path);
	snprintf(out, PLAYBACK_STABLE_ID_MAX, "%s",
			 length < PLAYBACK_STABLE_ID_MAX ? path : path + length - (PLAYBACK_STABLE_ID_MAX - 1));
}

bool PlaybackService_replacementQueued(PlaybackService* service) {
	if (!service)
		return false;
	bool queued = false;
	pthread_mutex_lock(&service->queue_mutex);
	for (size_t i = 0; i < service->queue_count && !queued; i++) {
		PlaybackCommandType type =
			service->queue[(service->queue_head + i) % PLAYBACK_COMMAND_CAPACITY].type;
		queued = type == PLAYBACK_CMD_LOAD || type == PLAYBACK_CMD_STOP ||
				 command_is_track_transition(type);
	}
	pthread_mutex_unlock(&service->queue_mutex);
	return queued;
}

bool PlaybackService_isTransitioning(PlaybackService* service) {
	if (!service)
		return false;
	uint32_t ss = __atomic_load_n(&service->published_source_state,
								  __ATOMIC_ACQUIRE);
	return (PlaybackState)(ss & 0xFFu) == PLAYBACK_STATE_TRANSITIONING;
}

uint64_t PlaybackService_snapshotRevision(const PlaybackService* service) {
	return service ? __atomic_load_n(&service->published_revision, __ATOMIC_ACQUIRE) : 0;
}

void PlaybackService_cancelTransition(PlaybackService* service,
									  PlaybackSourceType source) {
	if (!service)
		return;
	pthread_mutex_lock(&service->snapshot_mutex);
	PlaybackSnapshot* snapshot = &service->snapshot;
	if (snapshot->source != source || !snapshot->command_pending) {
		pthread_mutex_unlock(&service->snapshot_mutex);
		return;
	}
	PlaybackState restored = service->transition_previous_state;
	if (restored == PLAYBACK_STATE_TRANSITIONING)
		restored = PLAYBACK_STATE_STOPPED;
	snapshot->state = restored;
	snapshot->command_pending = false;
	snapshot->pending_command = PLAYBACK_CMD_NONE;
	snapshot->buffering = false;
	snapshot->seeking = false;
	PlaybackClock_setRunning(&service->clock, restored == PLAYBACK_STATE_PLAYING);
	audio_clock_reset(service, snapshot->position_ms,
					  restored == PLAYBACK_STATE_PLAYING);
	snapshot_publish(service);
	pthread_mutex_unlock(&service->snapshot_mutex);
}

uint64_t PlaybackService_submit(PlaybackService* service,
								const PlaybackCommand* command) {
	if (!service || !command)
		return 0;
	pthread_mutex_lock(&service->queue_mutex);
	if (__atomic_load_n(&service->stop_requested, __ATOMIC_ACQUIRE)) {
		pthread_mutex_unlock(&service->queue_mutex);
		return 0;
	}
	PlaybackCommand copy = *command;
	if (copy.request_id == 0)
		copy.request_id = service->next_request_id++;
	bool critical = command_is_critical(copy.type);
	if (!critical && service->queue_count >=
						 PLAYBACK_COMMAND_CAPACITY - PLAYBACK_RESERVED_CRITICAL) {
		/* Coalesce the newest seek/speed command before rejecting normal work. */
		if (command_is_coalescible(copy.type) && service->queue_count > 0) {
			size_t last = (service->queue_tail + PLAYBACK_COMMAND_CAPACITY - 1) %
						  PLAYBACK_COMMAND_CAPACITY;
			if (service->queue[last].type == copy.type &&
				service->queue[last].session_id == copy.session_id) {
				service->queue[last] = copy;
#if APP_DIAGNOSTICS
				__atomic_add_fetch(&service->diagnostics.commands_coalesced, 1, __ATOMIC_RELAXED);
#endif
				pthread_cond_signal(&service->queue_cond);
				pthread_mutex_unlock(&service->queue_mutex);
				return copy.request_id;
			}
		}
		pthread_mutex_unlock(&service->queue_mutex);
#if APP_DIAGNOSTICS
		__atomic_add_fetch(&service->diagnostics.commands_rejected, 1, __ATOMIC_RELAXED);
#endif
		return 0;
	}
	if (service->queue_count >= PLAYBACK_COMMAND_CAPACITY) {
		if (critical) {
			/* Critical commands have a reserved path even if a producer filled
			 * every slot with older work.  Drop one non-critical entry while
			 * retaining FIFO order for the remaining commands. */
			size_t drop = PLAYBACK_COMMAND_CAPACITY;
			for (size_t i = 0; i < service->queue_count; i++) {
				size_t idx = (service->queue_head + i) % PLAYBACK_COMMAND_CAPACITY;
				if (!command_is_critical(service->queue[idx].type)) {
					drop = i;
					break;
				}
			}
			if (drop < PLAYBACK_COMMAND_CAPACITY) {
				for (size_t i = drop; i + 1 < service->queue_count; i++) {
					size_t from = (service->queue_head + i + 1) % PLAYBACK_COMMAND_CAPACITY;
					size_t to = (service->queue_head + i) % PLAYBACK_COMMAND_CAPACITY;
					service->queue[to] = service->queue[from];
				}
				service->queue_tail = (service->queue_tail + PLAYBACK_COMMAND_CAPACITY - 1) %
									  PLAYBACK_COMMAND_CAPACITY;
				service->queue_count--;
#if APP_DIAGNOSTICS
				__atomic_add_fetch(&service->diagnostics.commands_coalesced, 1, __ATOMIC_RELAXED);
#endif
			} else {
				/* Repeated STOP/SHUTDOWN is idempotent; report the existing
				 * command as accepted instead of manufacturing another slot. */
				for (size_t i = 0; i < service->queue_count; i++) {
					size_t idx = (service->queue_head + i) % PLAYBACK_COMMAND_CAPACITY;
					if (service->queue[idx].type == copy.type) {
						uint64_t existing = service->queue[idx].request_id;
						pthread_mutex_unlock(&service->queue_mutex);
						return existing;
					}
				}
			}
		}
	}
	if (service->queue_count >= PLAYBACK_COMMAND_CAPACITY) {
		pthread_mutex_unlock(&service->queue_mutex);
#if APP_DIAGNOSTICS
		__atomic_add_fetch(&service->diagnostics.commands_rejected, 1, __ATOMIC_RELAXED);
#endif
		return 0;
	}
	service->queue[service->queue_tail] = copy;
	service->queue_tail = (service->queue_tail + 1) % PLAYBACK_COMMAND_CAPACITY;
	service->queue_count++;
	pthread_cond_signal(&service->queue_cond);
	pthread_mutex_unlock(&service->queue_mutex);
	return copy.request_id;
}

bool PlaybackService_readSnapshot(PlaybackService* service,
								  PlaybackSnapshot* snapshot_out) {
	if (!service || !snapshot_out)
		return false;
	pthread_mutex_lock(&service->snapshot_mutex);
	*snapshot_out = service->snapshot;
	pthread_mutex_unlock(&service->snapshot_mutex);
	if (snapshot_out->state == PLAYBACK_STATE_PLAYING ||
		snapshot_out->state == PLAYBACK_STATE_PAUSED) {
		uint64_t output_frames = __atomic_load_n(&service->audio_output_frames,
												 __ATOMIC_ACQUIRE);
		int output_rate = __atomic_load_n(&service->audio_output_rate,
										  __ATOMIC_ACQUIRE);
		int source_rate = snapshot_out->source_sample_rate > 0 ? snapshot_out->source_sample_rate : output_rate;
		int base_ms = __atomic_load_n(&service->audio_base_position_ms,
									  __ATOMIC_ACQUIRE);
		if (output_rate > 0 && source_rate > 0 &&
			__atomic_load_n(&service->audio_clock_running, __ATOMIC_ACQUIRE)) {
			uint64_t speed_milli = (uint64_t)(snapshot_out->speed > 0.0f ? lroundf(snapshot_out->speed * 1000.0f) : 1000);
			/* The callback reports output frames, so elapsed source time is
			 * output_frames / output_rate scaled by playback speed. */
			__uint128_t numerator = (__uint128_t)output_frames * speed_milli;
			uint64_t delta_ms = (uint64_t)(numerator / (uint64_t)output_rate);
			uint64_t position = (uint64_t)(base_ms < 0 ? 0 : base_ms) + delta_ms;
			if (snapshot_out->duration_ms > 0 &&
				position > (uint64_t)snapshot_out->duration_ms)
				position = (uint64_t)snapshot_out->duration_ms;
			snapshot_out->position_ms = position > INT32_MAX ? INT32_MAX : (int)position;
		}
	}
	return true;
}

bool PlaybackService_readInterpolatedSnapshot(PlaybackService* service,
											  PlaybackSnapshot* snapshot_out) {
	if (!PlaybackService_readSnapshot(service, snapshot_out))
		return false;
	if (snapshot_out->state != PLAYBACK_STATE_PLAYING || snapshot_out->buffering ||
		snapshot_out->seeking || snapshot_out->clock_monotonic_ms == 0)
		return true;
	/* readSnapshot() already derives position from output frames consumed by the
	 * audio callback. Once that clock has produced a frame, do not add wall time
	 * again: doing so makes progress/lyrics run ahead and also advances through
	 * an underrun where no audio was actually heard. Wall time is only a startup
	 * fallback before the first callback, when there are no consumed frames yet. */
	if (__atomic_load_n(&service->audio_output_frames, __ATOMIC_ACQUIRE) > 0)
		return true;
	uint64_t now = monotonic_ms();
	if (now <= snapshot_out->clock_monotonic_ms)
		return true;
	uint64_t elapsed = now - snapshot_out->clock_monotonic_ms;
	if (elapsed > PLAYBACK_STARTUP_INTERPOLATION_MAX_MS)
		elapsed = PLAYBACK_STARTUP_INTERPOLATION_MAX_MS;
	uint64_t speed_milli = snapshot_out->speed > 0.0f
							   ? (uint64_t)lroundf(snapshot_out->speed * 1000.0f)
							   : 1000u;
	__uint128_t delta = (__uint128_t)elapsed * speed_milli / 1000u;
	uint64_t position = (uint64_t)(snapshot_out->position_ms > 0
									   ? snapshot_out->position_ms
									   : 0) +
						(uint64_t)delta;
	if (snapshot_out->duration_ms > 0 && position > (uint64_t)snapshot_out->duration_ms)
		position = (uint64_t)snapshot_out->duration_ms;
	if (position > INT32_MAX)
		position = INT32_MAX;
	snapshot_out->position_ms = (int)position;
	return true;
}

void PlaybackService_updateOutputDevice(PlaybackService* service,
										PlaybackOutputRoute route, const char* name) {
	if (!service)
		return;
	char bounded[PLAYBACK_OUTPUT_DEVICE_MAX];
	snprintf(bounded, sizeof(bounded), "%s", name ? name : "");
	pthread_mutex_lock(&service->snapshot_mutex);
	if (!service->output_device_known || service->output_device_route != route ||
		strcmp(service->output_device_name, bounded) != 0) {
		service->output_device_known = true;
		service->output_device_route = route;
		memcpy(service->output_device_name, bounded, strlen(bounded) + 1);
		service->snapshot.display_mode = __atomic_load_n(&service->display_mode, __ATOMIC_ACQUIRE);
		/* Metadata-only: no clock reset, source transition or PCM reopen. */
		snapshot_publish(service);
	}
	pthread_mutex_unlock(&service->snapshot_mutex);
}

void PlaybackService_syncLegacy(PlaybackService* service,
								PlaybackSourceType source,
								const PlaybackSnapshot* snapshot) {
	if (!service || !snapshot)
		return;
	pthread_mutex_lock(&service->snapshot_mutex);
	PlaybackSnapshot previous = service->snapshot;
	bool transition = previous.command_pending ||
					  previous.state == PLAYBACK_STATE_TRANSITIONING;
	/* Player_stop() clears its compatibility metadata before Player_load() fills
	 * the replacement. During that intentional gap, do not publish an empty
	 * terminal item over the transition snapshot. */
	if (transition && source == previous.source &&
		snapshot->state == PLAYBACK_STATE_STOPPED &&
		!snapshot->stable_id[0] && !snapshot->uri[0]) {
		pthread_mutex_unlock(&service->snapshot_mutex);
		return;
	}
	/* An older load may still report while a newer one is already shown. */
	if (previous.command_pending && previous.pending_command == PLAYBACK_CMD_LOAD &&
		source == previous.source &&
		strcmp(previous.stable_id, snapshot->stable_id) != 0) {
		pthread_mutex_unlock(&service->snapshot_mutex);
		return;
	}
	uint64_t old_session = previous.session_id;
	bool item_changed = old_session == 0 || previous.source != source ||
						strcmp(previous.stable_id, snapshot->stable_id) != 0;
	service->snapshot = *snapshot;
	/* Publication sequence belongs to the service, not the adapter. RSS/YouTube
	 * build value snapshots from zero; importing their revision would hide state
	 * edges from retained UI layers and break monotonic consumer invalidation. */
	service->snapshot.revision = previous.revision;
	service->snapshot.source = source;
	/* The immediate display hint is also service-owned. A provider snapshot
	 * captured before screen-off/wake must not reopen the callback/worker gate. */
	service->snapshot.display_mode = __atomic_load_n(&service->display_mode,
													 __ATOMIC_ACQUIRE);
	if (item_changed)
		service->snapshot.session_id = ++service->next_session_id;
	else
		service->snapshot.session_id = old_session;
	if (transition && source == previous.source &&
		snapshot->state == PLAYBACK_STATE_STOPPED) {
		/* Player_load has populated the replacement metadata, but the decoder has
		 * not been started yet. Keep the UI in the same transition generation. */
		service->snapshot.state = PLAYBACK_STATE_TRANSITIONING;
		service->snapshot.buffering = true;
		service->snapshot.command_pending = true;
		service->snapshot.pending_command = previous.pending_command;
		service->snapshot.transition_generation = previous.transition_generation;
	} else if (snapshot->state != PLAYBACK_STATE_TRANSITIONING) {
		service->snapshot.command_pending = false;
		service->snapshot.pending_command = PLAYBACK_CMD_NONE;
	}
	if (service->snapshot.speed <= 0.0f)
		service->snapshot.speed = 1.0f;
	PlaybackClock_init(&service->clock, service->snapshot.source_sample_rate,
					   service->snapshot.output_sample_rate);
	PlaybackClock_setSpeed(&service->clock, service->snapshot.speed);
	PlaybackClock_reset(&service->clock, service->snapshot.position_ms);
	PlaybackClock_setRunning(&service->clock,
							 service->snapshot.state == PLAYBACK_STATE_PLAYING);
	audio_clock_reset(service, service->snapshot.position_ms,
					  service->snapshot.state == PLAYBACK_STATE_PLAYING);
	snapshot_publish(service);
	pthread_mutex_unlock(&service->snapshot_mutex);
}

bool PlaybackService_isAudioOnly(const PlaybackService* service) {
	return service && __atomic_load_n(&service->display_mode, __ATOMIC_ACQUIRE) ==
						  PLAYBACK_DISPLAY_AUDIO_ONLY;
}

void PlaybackService_setDisplayModeHint(PlaybackService* service,
										PlaybackDisplayMode mode) {
	if (service && __atomic_exchange_n(&service->display_mode, mode,
									   __ATOMIC_ACQ_REL) != (int)mode) {
		pthread_mutex_lock(&service->queue_mutex);
		pthread_cond_signal(&service->queue_cond);
		pthread_mutex_unlock(&service->queue_mutex);
	}
}

bool PlaybackService_readDiagnostics(PlaybackService* service,
									 PlaybackDiagnostics* diagnostics_out) {
	if (!service || !diagnostics_out)
		return false;
	memset(diagnostics_out, 0, sizeof(*diagnostics_out));
#if APP_DIAGNOSTICS
#define DIAG_COPY(field) \
	diagnostics_out->field = __atomic_load_n(&service->diagnostics.field, __ATOMIC_RELAXED)
	DIAG_COPY(audio_callback_calls);
	DIAG_COPY(audio_requested_frames);
	DIAG_COPY(audio_rendered_frames);
	DIAG_COPY(audio_silent_frames);
	DIAG_COPY(audio_underruns);
	DIAG_COPY(decoder_wakeups);
	DIAG_COPY(decoder_frames);
	DIAG_COPY(service_wakeups);
	DIAG_COPY(commands_processed);
	DIAG_COPY(commands_coalesced);
	DIAG_COPY(commands_rejected);
	DIAG_COPY(snapshot_publications);
	DIAG_COPY(maintenance_calls_visible);
	DIAG_COPY(maintenance_calls_audio_only);
	DIAG_COPY(ui_frames_visible);
	DIAG_COPY(ui_frames_audio_only);
	DIAG_COPY(ui_frame_max_ms);
	DIAG_COPY(ui_frames_over_refresh_budget);
	DIAG_COPY(ui_frames_over_25ms);
	DIAG_COPY(ui_frames_over_33ms);
	DIAG_COPY(gfx_calls_audio_only);
	DIAG_COPY(visualization_copies_audio_only);
	DIAG_COPY(optional_work_cancelled);
	DIAG_COPY(optional_work_quiescence_entries);
	DIAG_COPY(screen_off_entries);
	DIAG_COPY(screen_off_wakes);
	{
		uint64_t total = 0;
		for (size_t i = 0; i < PLAYBACK_FRAME_HISTOGRAM_BUCKETS; i++)
			total += __atomic_load_n(&service->ui_frame_histogram[i],
									 __ATOMIC_RELAXED);
		if (total > 0) {
			uint64_t ranks[3] = {
				(total + 1) / 2,
				(total * 95 + 99) / 100,
				(total * 99 + 99) / 100};
			uint64_t values[3] = {0, 0, 0};
			for (int q = 0; q < 3; q++) {
				uint64_t seen = 0;
				for (size_t i = 0; i < PLAYBACK_FRAME_HISTOGRAM_BUCKETS; i++) {
					seen += __atomic_load_n(&service->ui_frame_histogram[i],
											__ATOMIC_RELAXED);
					if (seen >= ranks[q]) {
						values[q] = i;
						break;
					}
				}
			}
			diagnostics_out->ui_frame_p50_ms = values[0];
			diagnostics_out->ui_frame_p95_ms = values[1];
			diagnostics_out->ui_frame_p99_ms = values[2];
		}
	}
#undef DIAG_COPY
#endif
	return true;
}

void PlaybackService_writeDiagnosticsFile(PlaybackService* service,
										  const char* path) {
#if APP_DIAGNOSTICS
	if (!service || !path || !path[0])
		return;
	PlaybackDiagnostics diagnostics;
	if (!PlaybackService_readDiagnostics(service, &diagnostics))
		return;
	FILE* file = fopen(path, "w");
	if (!file)
		return;
#define DIAG_LINE(name) fprintf(file, #name "=%llu\n", \
								(unsigned long long)diagnostics.name)
	DIAG_LINE(audio_callback_calls);
	DIAG_LINE(audio_requested_frames);
	DIAG_LINE(audio_rendered_frames);
	DIAG_LINE(audio_silent_frames);
	DIAG_LINE(audio_underruns);
	DIAG_LINE(decoder_wakeups);
	DIAG_LINE(decoder_frames);
	DIAG_LINE(service_wakeups);
	DIAG_LINE(commands_processed);
	DIAG_LINE(commands_coalesced);
	DIAG_LINE(commands_rejected);
	DIAG_LINE(snapshot_publications);
	DIAG_LINE(maintenance_calls_visible);
	DIAG_LINE(maintenance_calls_audio_only);
	DIAG_LINE(ui_frames_visible);
	DIAG_LINE(ui_frames_audio_only);
	DIAG_LINE(ui_frame_p50_ms);
	DIAG_LINE(ui_frame_p95_ms);
	DIAG_LINE(ui_frame_p99_ms);
	DIAG_LINE(ui_frame_max_ms);
	DIAG_LINE(ui_frames_over_refresh_budget);
	DIAG_LINE(ui_frames_over_25ms);
	DIAG_LINE(ui_frames_over_33ms);
	DIAG_LINE(gfx_calls_audio_only);
	DIAG_LINE(visualization_copies_audio_only);
	DIAG_LINE(optional_work_cancelled);
	DIAG_LINE(optional_work_quiescence_entries);
	DIAG_LINE(screen_off_entries);
	DIAG_LINE(screen_off_wakes);
#undef DIAG_LINE
	fclose(file);
#else
	(void)service;
	(void)path;
#endif
}

#if APP_DIAGNOSTICS
#define DIAG_ADD(service, field, value) \
	__atomic_add_fetch(&(service)->diagnostics.field, (value), __ATOMIC_RELAXED)
#else
#define DIAG_ADD(service, field, value) ((void)(service), (void)(value))
#endif

void PlaybackService_noteAudioCallback(PlaybackService* service,
									   uint64_t requested_frames,
									   uint64_t rendered_frames,
									   uint64_t silent_frames,
									   bool underrun) {
	if (!service)
		return;
	DIAG_ADD(service, audio_callback_calls, 1);
	DIAG_ADD(service, audio_requested_frames, requested_frames);
	DIAG_ADD(service, audio_rendered_frames, rendered_frames);
	DIAG_ADD(service, audio_silent_frames, silent_frames);
	if (underrun)
		DIAG_ADD(service, audio_underruns, 1);
}

void PlaybackService_noteDecoderWakeup(PlaybackService* service,
									   uint64_t decoded_frames) {
	if (!service)
		return;
	DIAG_ADD(service, decoder_wakeups, 1);
	DIAG_ADD(service, decoder_frames, decoded_frames);
}

void PlaybackService_noteUiFrame(PlaybackService* service, bool audio_only) {
	if (!service)
		return;
	if (audio_only)
		DIAG_ADD(service, ui_frames_audio_only, 1);
	else
		DIAG_ADD(service, ui_frames_visible, 1);
}

void PlaybackService_noteUiFrameTiming(PlaybackService* service, bool audio_only,
									   uint32_t elapsed_ms) {
	if (!service)
		return;
	if (audio_only) {
		DIAG_ADD(service, ui_frames_audio_only, 1);
		return;
	}
	DIAG_ADD(service, ui_frames_visible, 1);
#if APP_DIAGNOSTICS
	if (elapsed_ms >= PLAYBACK_FRAME_HISTOGRAM_BUCKETS)
		elapsed_ms = PLAYBACK_FRAME_HISTOGRAM_BUCKETS - 1;
	__atomic_add_fetch(&service->ui_frame_histogram[elapsed_ms], 1,
					   __ATOMIC_RELAXED);
	if (elapsed_ms > PLAYBACK_REFRESH_BUDGET_MS)
		DIAG_ADD(service, ui_frames_over_refresh_budget, 1);
	if (elapsed_ms > 25)
		DIAG_ADD(service, ui_frames_over_25ms, 1);
	if (elapsed_ms > 33)
		DIAG_ADD(service, ui_frames_over_33ms, 1);
	uint64_t previous = __atomic_load_n(&service->diagnostics.ui_frame_max_ms,
										__ATOMIC_RELAXED);
	while (elapsed_ms > previous &&
		   !__atomic_compare_exchange_n(&service->diagnostics.ui_frame_max_ms,
										&previous, elapsed_ms, false,
										__ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
		/* `previous` is refreshed by compare_exchange on failure. */
	}
#else
	(void)elapsed_ms;
#endif
}

void PlaybackService_noteGfxCallAudioOnly(PlaybackService* service) {
	if (service)
		DIAG_ADD(service, gfx_calls_audio_only, 1);
}

void PlaybackService_noteVisualizationCopyAudioOnly(PlaybackService* service) {
	if (service)
		DIAG_ADD(service, visualization_copies_audio_only, 1);
}

void PlaybackService_noteOptionalWorkCancelled(PlaybackService* service) {
	if (service)
		DIAG_ADD(service, optional_work_cancelled, 1);
}

void PlaybackService_noteOptionalWorkQuiesced(PlaybackService* service) {
	if (service)
		DIAG_ADD(service, optional_work_quiescence_entries, 1);
}

void PlaybackService_noteScreenOffEntry(PlaybackService* service) {
	if (service)
		DIAG_ADD(service, screen_off_entries, 1);
}

void PlaybackService_noteScreenOffWake(PlaybackService* service) {
	if (service)
		DIAG_ADD(service, screen_off_wakes, 1);
}

#undef DIAG_ADD

void PlaybackService_reportRenderedFrames(PlaybackService* service,
										  uint64_t output_frames,
										  int output_sample_rate) {
	if (!service || output_sample_rate <= 0 || output_frames == 0 ||
		!__atomic_load_n(&service->audio_clock_running, __ATOMIC_ACQUIRE))
		return;
	__atomic_store_n(&service->audio_output_rate, output_sample_rate, __ATOMIC_RELEASE);
	__atomic_fetch_add(&service->audio_output_frames, output_frames, __ATOMIC_ACQ_REL);
}

int PlaybackService_globalInit(void) {
	if (global_service)
		return 0;
	global_service = PlaybackService_create();
	if (!global_service)
		return -1;
	if (PlaybackService_start(global_service) != 0) {
		PlaybackService_destroy(global_service);
		global_service = NULL;
		return -1;
	}
	return 0;
}

void PlaybackService_globalQuit(void) {
	PlaybackService_destroy(global_service);
	global_service = NULL;
}

PlaybackService* PlaybackService_global(void) {
	return global_service;
}
