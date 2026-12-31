#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>

/* What the user has set, for this app alone. Each setting has a few values to choose from (settings.c has them all). They
 * are read by any thread, also by the one that plays, and changed by the UI's. */
typedef enum {
	SET_SCREEN_OFF,	  /* seconds without a button while music plays; 0: never */
	SET_WORDS,		  /* the player shows the words and not the cover, from song to song */
	SET_WORDS_LOOK,	  /* a LyricsLook (ui_lyrics.h) */
	SET_BASS_FILTER,  /* Hz: what is below is taken out for the speaker; 0: nothing */
	SET_LIMITER,	  /* 0..3: how early loud peaks are softened */
	SET_SOURCE_RATE,  /* the device plays each song at its own rate, if it can */
	SET_RESAMPLER,	  /* 0..2, the finest */
	SET_JOIN,		  /* JoinMode, nxav/song_join.h */
	SET_LEVEL,		  /* songs as loud as each other: LEVEL_... (core/song_level.h) */
	SET_EARS,		  /* EARS_...: for whatever is worn */
	SET_BUFFER,		  /* frames the sound device is given at a time */
	SET_EFFECTS,	  /* 0..3: how much glass and blur */
	SET_STILL,		  /* fewer things move */
	SET_LIGHT,		  /* the pages are light */
	SET_FAST,		  /* the processor is always as fast as it can be */
	SET_PORT_DAC,	  /* the bottom port is for a DAC while the app is open (nxav/usb_dac_port.h) */
	SET_KEEP_PLAYING, /* the system's player goes on when the app is left (core/background.h) */
	SET_PHONE,		  /* a phone nearby may play here (features/phone) */
	SET_WIFI_RESTS,	  /* in the dark, while nobody needs it (common/wifi_rest.h) */
	SETTINGS
} Setting;

enum { LEVEL_OFF,
	   LEVEL_SONG,
	   LEVEL_ALBUM };
enum { EARS_WIDE,	 /* as it was mixed */
	   EARS_NATURAL, /* a little of each side in the other ear, as from loudspeakers */
	   EARS_MONO };

void Settings_open(void);
void Settings_close(void);
void Settings_tick(void); /* written to the card a moment after the last change */

int Settings_get(Setting which);
void Settings_set(Setting which, int value);
void Settings_step(Setting which, int by); /* to the next one of its values, +1 or -1, round */
const char* Settings_label(Setting which); /* what it is set to; to be translated */
float Settings_limiterThreshold(void);	   /* of full scale; 0: off */

#endif
