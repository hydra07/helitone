#ifndef HELITONE_SOUND_OUT_H
#define HELITONE_SOUND_OUT_H

#include <stdbool.h>
#include "nxav/audio_engine.h"
#include "playback/playback_types.h"

/* Where the player's sound goes: which device, at which rate, how loud, and what it is called. The player calls this
 * with its lock held. */

/* What a file goes out with. `of_file`: nobody but the player has the device, so a DAC may get the file as it is. */
void SoundOut_choose(AudioEngine* engine, int bits, bool of_file);
int SoundOut_rate(AudioEngine* engine, int source_rate); /* 0: nothing in particular */
/* From now on through the system's mixer, whatever the device could do: somebody else opens it as well. */
void SoundOut_share(void);
/* The device at this rate, or at the usual one when it does not open. False: neither does. It is not touched when it is
 * open already as it is wanted. */
bool SoundOut_open(AudioEngine* engine, int rate);
/* Another way, or something about it is new: closed and opened again. What played goes on. */
bool SoundOut_reopen(AudioEngine* engine, int rate);
void SoundOut_level(AudioEngine* engine, float part);

PlaybackOutputRoute SoundOut_route(void);
/* The name of a DAC is read when it comes, and told to the service. `anew`: whatever is known already. */
void SoundOut_name(bool anew);
const char* SoundOut_nameOf(PlaybackOutputRoute route); /* "": there is none */

int SoundOut_waitingBlocks(const AudioEngine* engine); /* so many it holds when it asks for more */
int SoundOut_delayMs(const AudioEngine* engine);

#endif
