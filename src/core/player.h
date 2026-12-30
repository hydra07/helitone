#ifndef HELITONE_PLAYER_H
#define HELITONE_PLAYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nxav/audio_format.h"
#include "nxav/song_join.h"

/* What is heard: a file of the card or one that still comes from the net, or sound that somebody else has (the radio,
 * a phone). One at a time. The pages do not call this, the playback service does (core/playback). */

int Player_init(void); /* 0: there is sound */
void Player_quit(void);
void Player_update(void);				   /* now and then: whether the song is over */
void Player_share(void);				   /* somebody else is about to open the device too: what plays goes on through the mixer */
void Player_processAudioRouteEvents(void); /* headphones and speakers that came or went; the service's thread */
void Player_release(void);				   /* stops, and returns when another program can have the sound device */

/* ---- how far ahead it decodes: a song, hours of talk, or not at all, where the sound comes from somebody else */

typedef enum { PLAYER_PROFILE_MUSIC,
			   PLAYER_PROFILE_RADIO,
			   PLAYER_PROFILE_LONGFORM } PlayerProfile;
void Player_setPlaybackProfile(PlayerProfile profile);

/* ---- a file */

AudioFormat Player_detectFormat(const char* path);
int Player_load(const char* path);
int Player_loadAt(const char* path, int ms); /* 0: it is open, and waits there */
int Player_play(void);
void Player_pause(void);
void Player_togglePause(void);
void Player_stop(void);
void Player_seek(int ms);
void Player_setPlaybackSpeed(float times); /* the voices stay as high as they are */

bool Player_nearEnd(void);				 /* all of it is read, and some seconds are still to be heard */
bool Player_takeNaturalCompletion(void); /* it was heard to its end; true once */
/* Somebody waits for a piece of the song from the net, and need not any more: it was stopped, or sought in, or
 * another one was chosen. Any thread. */
bool Player_givesUpWaiting(void);

/* ---- the next one, without a gap */

/* What is loaded when this one ends, or NULL: nobody knows, or nothing is. It is opened ahead of time, and is heard at
 * once then: Player_takeNaturalCompletion says so, and Player_loadAt only makes it the one that plays. It may be told
 * as often as one likes, and differently. The service's thread. */
void Player_expect(const char* path);
int Player_expectedMs(const char* path); /* how long that one is; 0: it is not open yet */
bool Player_follows(void);				 /* it is heard already */
/* A JoinMode (nxav/song_join.h): how the two go together. Anything but JOIN_NONE wants to know the next one a minute
 * before. */
void Player_setJoin(int mode);
/* Whom to ask when somebody sings: no word is cut off there, and no two sing at once. Before the first song. */
void Player_setSung(SungFinder sung);

/* ---- sound of somebody else's: `pull` gives so many frames for two ears, or fewer */

typedef size_t (*PlayerPull)(int16_t* sound, size_t frames);
void Player_setExternalAudioSource(PlayerPull pull);
void Player_clearExternalAudioSource(PlayerPull pull); /* only when it is still that one */
void Player_setSampleRate(int rate);
void Player_resetSampleRate(void);
void Player_resumeAudio(void);
void Player_pauseAudio(void);

/* ---- the device */

void Player_setVolume(float part);
int Player_soundDelayMs(void);				 /* what it has taken is heard so much later, more or less */
uint32_t Player_audioStarvedCallbacks(void); /* how often it had to go without, since the start */

#endif
