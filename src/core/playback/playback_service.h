#ifndef PLAYBACK_SERVICE_H
#define PLAYBACK_SERVICE_H

#include <stdbool.h>
#include <stdint.h>

#include "playback_types.h"

#ifndef APP_DIAGNOSTICS
#define APP_DIAGNOSTICS 0
#endif

typedef struct PlaybackService PlaybackService;

typedef void (*PlaybackMaintenanceFn)(void* context);

/* Source teardown is registered by feature adapters at app startup.  The
 * playback core owns the active-source slot and invokes only the selected
 * feature's callback; it must not include feature/provider headers. */
typedef void (*PlaybackSourceStopFn)(void* context);
typedef bool (*PlaybackSourceActiveFn)(void* context);

typedef struct {
	uint64_t audio_callback_calls;
	uint64_t audio_requested_frames;
	uint64_t audio_rendered_frames;
	uint64_t audio_silent_frames;
	uint64_t audio_underruns;
	uint64_t decoder_wakeups;
	uint64_t decoder_frames;
	uint64_t service_wakeups;
	uint64_t commands_processed;
	uint64_t commands_coalesced;
	uint64_t commands_rejected;
	uint64_t snapshot_publications;
	uint64_t maintenance_calls_visible;
	uint64_t maintenance_calls_audio_only;
	uint64_t ui_frames_visible;
	uint64_t ui_frames_audio_only;
	uint64_t ui_frame_p50_ms;
	uint64_t ui_frame_p95_ms;
	uint64_t ui_frame_p99_ms;
	uint64_t ui_frame_max_ms;
	uint64_t ui_frames_over_refresh_budget;
	uint64_t ui_frames_over_25ms;
	uint64_t ui_frames_over_33ms;
	uint64_t gfx_calls_audio_only;
	uint64_t visualization_copies_audio_only;
	uint64_t optional_work_cancelled;
	uint64_t optional_work_quiescence_entries;
	uint64_t screen_off_entries;
	uint64_t screen_off_wakes;
} PlaybackDiagnostics;

/* Domain queue operations are dispatched outside the snapshot mutex on the
 * service thread.  The feature adapter owns its queue/history data; the core
 * owns when the command is accepted and which session it targets. */
/* The adapter receives the immutable command copy that was accepted by the
 * service. Passing only the enum loses payloads such as seek deltas and
 * playback speed between the queue and the source implementation. */
typedef void (*PlaybackSourceCommandFn)(const PlaybackCommand* command,
										void* context);

/* Pure clock helpers are public so they can be tested without SDL/ALSA. */
void PlaybackClock_init(PlaybackClock* clock, int source_sample_rate,
						int output_sample_rate);
void PlaybackClock_reset(PlaybackClock* clock, int position_ms);
void PlaybackClock_setSpeed(PlaybackClock* clock, float speed);
void PlaybackClock_setRunning(PlaybackClock* clock, bool running);
void PlaybackClock_addOutputFrames(PlaybackClock* clock, uint64_t output_frames);
int PlaybackClock_positionMs(const PlaybackClock* clock);

/* A service owns one control thread and one immutable-snapshot publication. */
PlaybackService* PlaybackService_create(void);
int PlaybackService_start(PlaybackService* service);
void PlaybackService_stop(PlaybackService* service);
void PlaybackService_destroy(PlaybackService* service);

/* Register a low-rate control-side maintenance hook.  It is invoked by the
 * service deadline loop, never by the audio callback, and may be cleared
 * before the engine is torn down. */
void PlaybackService_setMaintenanceCallback(PlaybackService* service,
											PlaybackMaintenanceFn callback,
											void* context);
/* Explicit audio-only maintenance boundary. The service selects this hook
 * whenever the display-mode hint is PLAYBACK_DISPLAY_AUDIO_ONLY. Keeping a
 * separate callback prevents future visible/UI maintenance from leaking into
 * the screen-off control path. */
void PlaybackService_setAudioOnlyMaintenanceCallback(PlaybackService* service,
													 PlaybackMaintenanceFn callback,
													 void* context);
/* With the screen off nothing has to be looked at more than once a second while a file simply
 * plays: the maintenance says so each time, and whoever knows that an end is near takes it back. */
void PlaybackService_setUneventful(PlaybackService* service, bool uneventful);

/* Register source-specific stop/activity hooks without creating a dependency
 * from core/playback to feature code.  Re-registering a source replaces its
 * previous hooks and is safe before that feature has been initialized. */
bool PlaybackService_registerSourceHandler(PlaybackService* service,
										   PlaybackSourceType source,
										   PlaybackSourceStopFn stop,
										   PlaybackSourceActiveFn is_active,
										   PlaybackSourceCommandFn command,
										   void* context);
void PlaybackService_setActiveSource(PlaybackService* service,
									 PlaybackSourceType source);
PlaybackSourceType PlaybackService_activeSource(PlaybackService* service);
bool PlaybackService_isPlaying(PlaybackService* service);
void PlaybackService_stopActive(PlaybackService* service);

/* Device-control publication, independent of source and playback clock. */
void PlaybackService_updateOutputDevice(PlaybackService* service,
										PlaybackOutputRoute route, const char* name);

/* A transition owns the current presentation/session until its source adapter
 * publishes the replacement item. STOPPED is reserved for a real terminal
 * stop, so visible and screen-off loops cannot leave the player during the
 * normal stop -> load -> play gap. */
bool PlaybackService_beginTransition(PlaybackService* service,
									 PlaybackSourceType source,
									 PlaybackCommandType command);
void PlaybackService_completeTransition(PlaybackService* service,
										PlaybackSourceType source,
										bool success, int error_code);
/* Cancel a relative transition that had no target (for example NEXT at the
 * end of a queue). Restores the exact pre-transition play/pause state. */
void PlaybackService_cancelTransition(PlaybackService* service,
									  PlaybackSourceType source);
bool PlaybackService_isTransitioning(PlaybackService* service);

/* Replace whatever plays with `item`. The snapshot shows it, in transition, before
 * this returns; its source's handler then gets PLAYBACK_CMD_LOAD on the service
 * thread and does the slow part: opening the file and the output device. */
bool PlaybackService_load(PlaybackService* service, const PlaybackItem* item);
/* The identity of a local file: its path, or the end of a path too long for the
 * field, which is where two files of one folder differ. */
void PlaybackService_stableIdOfPath(char out[PLAYBACK_STABLE_ID_MAX], const char* path);
/* A load, a skip or a stop is waiting behind the current command, so what that one
 * is about to start would be gone again at once. */
bool PlaybackService_replacementQueued(PlaybackService* service);

/* Returns a non-zero request ID, or 0 when the bounded queue rejects a command. */
uint64_t PlaybackService_submit(PlaybackService* service,
								const PlaybackCommand* command);

/* Snapshot is copied; the returned address never escapes the caller. */
uint64_t PlaybackService_snapshotRevision(const PlaybackService* service);
bool PlaybackService_readSnapshot(PlaybackService* service,
								  PlaybackSnapshot* snapshot_out);
/* Copy a snapshot and provide a short startup interpolation before the first
 * audio callback. Once consumed output frames exist, that audio clock is the
 * sole position source; this avoids advancing through underruns or counting
 * elapsed time twice. Interpolation is disabled for paused/buffering/seeking/
 * error states and is clamped to the immutable duration. */
bool PlaybackService_readInterpolatedSnapshot(PlaybackService* service,
											  PlaybackSnapshot* snapshot_out);

/* Lock-free callback/UI gate.  The audio callback uses this instead of
 * reading the snapshot mutex while the display is suspended. */
bool PlaybackService_isAudioOnly(const PlaybackService* service);
void PlaybackService_setDisplayModeHint(PlaybackService* service,
										PlaybackDisplayMode mode);

/* Temporary bridge while legacy Player code is migrated feature by feature. */
void PlaybackService_syncLegacy(PlaybackService* service,
								PlaybackSourceType source,
								const PlaybackSnapshot* snapshot);

bool PlaybackService_readDiagnostics(PlaybackService* service,
									 PlaybackDiagnostics* diagnostics_out);
/* Optional UI-thread dump used by the physical power/latency harness. */
void PlaybackService_writeDiagnosticsFile(PlaybackService* service,
										  const char* path);

/* These are no-ops in release builds unless APP_DIAGNOSTICS=1. */
void PlaybackService_noteAudioCallback(PlaybackService* service,
									   uint64_t requested_frames,
									   uint64_t rendered_frames,
									   uint64_t silent_frames,
									   bool underrun);
void PlaybackService_noteDecoderWakeup(PlaybackService* service,
									   uint64_t decoded_frames);
void PlaybackService_noteUiFrame(PlaybackService* service, bool audio_only);
/* Visible-frame interval telemetry. It is a no-op unless diagnostics are
 * enabled, so the production frame boundary does not pay for histogram work. */
void PlaybackService_noteUiFrameTiming(PlaybackService* service, bool audio_only,
									   uint32_t elapsed_ms);
void PlaybackService_noteGfxCallAudioOnly(PlaybackService* service);
void PlaybackService_noteVisualizationCopyAudioOnly(PlaybackService* service);
void PlaybackService_noteOptionalWorkCancelled(PlaybackService* service);
void PlaybackService_noteOptionalWorkQuiesced(PlaybackService* service);
void PlaybackService_noteScreenOffEntry(PlaybackService* service);
void PlaybackService_noteScreenOffWake(PlaybackService* service);

/* Test/engine hook: the service remains the logical-state writer. */
void PlaybackService_reportRenderedFrames(PlaybackService* service,
										  uint64_t output_frames,
										  int output_sample_rate);

/* Process-wide facade used during migration from the old Player API. */
int PlaybackService_globalInit(void);
void PlaybackService_globalQuit(void);
PlaybackService* PlaybackService_global(void);

#endif
