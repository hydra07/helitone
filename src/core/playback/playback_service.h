#ifndef PLAYBACK_SERVICE_H
#define PLAYBACK_SERVICE_H

#include <stdbool.h>
#include <stdint.h>

#include "playback_types.h"

typedef struct PlaybackService PlaybackService;

typedef void (*PlaybackMaintenanceFn)(void* context);

/* Source teardown is registered by feature adapters at app startup.  The
 * playback core owns the active-source slot and invokes only the selected
 * feature's callback; it must not include feature/provider headers. */
typedef void (*PlaybackSourceStopFn)(void* context);
typedef bool (*PlaybackSourceActiveFn)(void* context);

/* Domain queue operations are dispatched outside the snapshot mutex on the
 * service thread.  The feature adapter owns its queue/history data; the core
 * owns when the command is accepted and which session it targets. */
/* The adapter receives the immutable command copy that was accepted by the
 * service. Passing only the enum loses payloads such as seek deltas and
 * playback speed between the queue and the source implementation. */
typedef void (*PlaybackSourceCommandFn)(const PlaybackCommand* command,
										void* context);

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

/* Test/engine hook: the service remains the logical-state writer. */
void PlaybackService_reportRenderedFrames(PlaybackService* service,
										  uint64_t output_frames,
										  int output_sample_rate);

/* Process-wide facade used during migration from the old Player API. */
int PlaybackService_globalInit(void);
void PlaybackService_globalQuit(void);
PlaybackService* PlaybackService_global(void);

#endif
