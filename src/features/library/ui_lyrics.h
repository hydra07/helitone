#ifndef UI_LYRICS_H
#define UI_LYRICS_H

#include <stdbool.h>
#include <SDL2/SDL.h>

/*
 * The lyrics of Now Playing: large lines on the left, the one being sung bright and a
 * little above the middle, the others the fainter the further they are.
 *   - the next line: the page glides up as if the lines hung on each other, every one
 *     setting off a moment after the one above it;
 *   - it lights up from left to right, word by word where the lyrics have times for
 *     words, in one sweep where they only have one for the line;
 *   - a long break shows three dots that fill until the singing goes on;
 *   - lyrics without times drift by with the song.
 *
 * Or around the record: it lies at the left, the lines stand out from its rim like the
 * hours of a clock, and with every line it turns on by one. The one being sung is level.
 *
 * A line is painted once, into a texture. Moving it is a GPU sprite's new position
 * (ui_player_layers.h), and between two lines there is nothing to do at all.
 */

typedef enum { LYRICS_LINES,
			   LYRICS_AROUND, /* the record; only where the GPU can turn a picture, else as lines */
			   LYRICS_LOOKS } LyricsLook;

/* Where they stand: on every full render of the page. */
void LyricsStage_place(SDL_Rect area, LyricsLook look);
/* How much of them shows while the page changes, 0..1. */
void LyricsStage_setStrength(float strength);
/* The line the user has moved to, or -1 to follow the song. */
void LyricsStage_browse(int line);
/* The line in the middle of the page, or the last one before a break. */
int LyricsStage_line(void);

bool LyricsStage_needsRefresh(int position_ms, bool playing);
/* Moves everything on and lists the sprites. Does not present. */
void LyricsStage_render(int position_ms, bool playing);
/* Off the page and out of memory. */
void LyricsStage_clear(void);

#endif
