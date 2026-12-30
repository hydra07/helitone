#ifndef SONG_LEVEL_H
#define SONG_LEVEL_H

#include <stdbool.h>

#include "nxav/audio_decoder.h"

/* Songs as loud as each other (SET_LEVEL). What a file says of itself is taken (ReplayGain, R128); one that says nothing is
 * listened to while it plays for the first time, and is right from the second time on: nothing is decoded for that alone. */
void SongLevel_close(void);
/* For a song that was just opened: how loud it is to be played. Asks its tags. */
void SongLevel_begin(AudioDecoderInfo* decoder, const char* path);
/* It has been decoded to its end: if it was listened to, that is kept. */
void SongLevel_learn(const AudioDecoderInfo* decoder);

#endif
