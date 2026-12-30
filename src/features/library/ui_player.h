#ifndef UI_PLAYER_H
#define UI_PLAYER_H

#include <SDL2/SDL.h>
#include <stdbool.h>
#include "platform/platform.h"

/*
 * Now Playing: the one page of everything that plays, a song, a radio station, a podcast
 * or a video from YouTube.
 *
 * The page itself is nothing but the backdrop made of the cover. All that is on it are
 * pictures the GPU puts in their places (ui_sprites.h), so a new song, the other view or a
 * pressed button never paints the page a second time, and what moves does so at the
 * panel's own rate.
 *
 * There are two views: the cover (of music with its record), the name beside it and the
 * visualiser; and the words, lyrics or captions, under a small cover. What both of them
 * have goes from its place in the one to its place in the other.
 */

/* What the page shows besides the state and the time, which are the playback service's.
 * The texts are only read while the page is rendered. */
typedef struct {
	const char* id; /* of what plays: with another one its name comes in. NULL: the service's */
	/* the strip at the top */
	const char* kind;  /* NULL: the file's format and sample rate */
	const char* from;  /* of a phone, whose name is `kind`: which app of it plays; NULL or "": it does not say */
	int number, count; /* which one of how many; count 0 says nothing about that */
	/* the name; NULL: the service's title, artist and album */
	const char *title, *text, *detail;
	const char* about;			 /* some lines of text above a lower visualiser */
	const char *previous, *next; /* the names of what is before and after it; NULL: nothing */
	bool on_the_way;			 /* it does not play yet: the service still has the last one's picture */
	const char* cover_name;		 /* while it has no picture one is made from this (name_cover.h);
							   NULL: from what the service knows */
	/* the view with the words, and what that says when there are none */
	bool words;
	const char* no_words;
	/* music has a record under its cover, and shuffle and repeat right of the timeline */
	bool music, shuffle, repeat;
	bool elsewhere; /* on a phone: its order is set there, and no file lies beside the song */
	/* what is long has its speed there, and how much of it is left instead of its length */
	float speed;
	int duration_ms; /* for when the service does not know; 0 */
	/* what is live has no timeline, but how its stream is doing */
	bool live;
	const char* stream;
	float buffer; /* 0..1 */
} PlayerPage;

/* The state of the page, whenever it has changed. */
void PlayerUI_render(SDL_Surface* screen, StatusSign show_setting, const PlayerPage* page);
/* How wide the cover is on it: who opens it has that one at hand, and it is there at once. */
int PlayerUI_coverSide(const SDL_Surface* screen);
/* The same for a song of the library. `track_number` counts from 1. */
void render_playing(SDL_Surface* screen, StatusSign show_setting, bool shuffle_enabled,
					bool repeat_enabled, int track_number, int track_count, const char* previous, const char* next);
/* Between two of those, once a frame: true when there is something to present. */
bool PlayerUI_tick(void);
/* Another page, or another source: forget what was shown. */
void PlayerUI_reset(void);

/* What is playing, taken once a frame so that every part shows the same moment. True when
 * more than the position has changed: the page has to be rendered. */
bool PlayerUI_captureVisualSnapshot(void);
void PlayerUI_clearVisualSnapshot(void);

/* A button that takes a moment to be heard is answered over the cover at once. */
typedef enum {
	PLAYER_BUTTON_NONE = 0,
	PLAYER_BUTTON_PREVIOUS,
	PLAYER_BUTTON_NEXT,
	PLAYER_BUTTON_PLAY,
	PLAYER_BUTTON_SEEK /* the timeline answers */
} PlayerButton;
void PlayerUI_pressed(PlayerButton button);
/* A line at the foot of the page for a moment. */
void PlayerUI_showNotice(const char* text);
/* The same for longer, from outside: false, and nothing is shown, unless a player's page is open. */
bool PlayerUI_tell(const char* text);
void PlayerUI_showSeekFeedback(int delta_ms, int target_ms);
/* L2: the next shape of the timeline, and its name. */
void PlayerUI_nextVisualizer(void);
void PlayerUI_clearFeedback(void);

/* Going through the lyrics by hand: the page stays with the chosen line until it is left. */
bool PlayerUI_browseLyrics(int step); /* +1, -1; false: there are none */
int PlayerUI_browsedLine(void);		  /* -1: the page follows the song */
void PlayerUI_leaveBrowsing(void);

#endif
