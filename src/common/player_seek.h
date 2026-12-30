#ifndef PLAYER_SEEK_H
#define PLAYER_SEEK_H

#include "playback/playback_types.h"

/*
 * LEFT and RIGHT on the player page. The first tap is heard at once; while the button is
 * held its steps add up, and what is sought a few times a second is the place they have
 * come to by then, not one step from wherever the decoder has got. The page answers every
 * step itself.
 */
void PlayerSeek_step(PlaybackSourceType source, int delta_ms);
/* Once a frame, while the page is there. */
void PlayerSeek_tick(void);
/* Another song, or another page. */
void PlayerSeek_reset(void);

#endif
