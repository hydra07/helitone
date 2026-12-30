#ifndef BACKGROUND_H
#define BACKGROUND_H

#include <stdbool.h>

#include "nxav/audio_format.h"
#include "resume.h"

/* What plays goes on when the app is left, also in a game, where the system has a player of its own that does that: with its
 * widget over a game, the balance between game and music, the headset's buttons and what happens at a sleep.
 *
 * nx-bridge knows how it is told ("keep", "kept"). It is left alone unless something is handed over: when the user leaves the
 * app and wants the sound to go on, and when the app is opened while it plays. On a system without one the app ends with its
 * sound. */

typedef struct {
	bool song;		   /* a song of the card: */
	ResumePlace place; /* which, among which others, and where in it */
	bool station;	   /* or a station: */
	char url[512];
	bool shuffle, repeat;
} BackgroundPlay;

/* The system has one */
bool Background_available(void);

/* Whether that player can open such a file. One that it cannot it would say it plays, without a sound. */
bool Background_knows(AudioFormat format, const char* path);

/* At the start of the app, before Resume_open. True: something plays there; it goes on here, and the player ends. `plays_here`
 * false: it is only asked where the last song was. In any case play->place is that, if this app has given it away. */
bool Background_takeBack(BackgroundPlay* play, bool plays_here);

/* On the way out. While the app still plays: the player starts and opens it. */
bool Background_prepare(const BackgroundPlay* play);
/* When the app has let go of the sound device: it goes on from play->place. */
bool Background_goOn(const BackgroundPlay* play);

#endif
