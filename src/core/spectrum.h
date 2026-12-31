#ifndef __SPECTRUM_H__
#define __SPECTRUM_H__

#include <stdbool.h>
#include <SDL2/SDL.h>

/*
 * The player's visualiser. It listens to what the speaker plays (nxav/sound_ear.h), 60 times a
 * second while the page is in use, and moves the way a level meter does: up at once,
 * down like something falling.
 *
 * It is the page's timeline as well: from its left end to its right one it is the song.
 * What has been heard has the colour, what is still to come is a faint white. When the
 * music stops, a row of dots or a line is left that says the same.
 *
 * Bars, Blocks, Wave, Pulse and Comets are GPU sprites cut from one small picture, so a
 * frame of them costs an FFT and a list of rectangles: nothing is painted and nothing
 * uploaded. Line, Mirror, Aurora and Scope are curves, which the GPU draws from their corners (spectrum_curves.h).
 */
typedef enum {
	SPECTRUM_TYPE_BARS = 0, // from the ground up, with caps that hang in the air
	SPECTRUM_TYPE_LINE,		// a glowing curve over a soft body
	SPECTRUM_TYPE_MIRROR,	// the same curve around the middle
	SPECTRUM_TYPE_BLOCKS,	// a ladder of lights
	SPECTRUM_TYPE_WAVE,		// round bars around the middle
	SPECTRUM_TYPE_PULSE,	// the same, the bass in the middle and the treble at both ends
	SPECTRUM_TYPE_COMETS,	// a point of light in each band, and what it leaves behind
	SPECTRUM_TYPE_AURORA,	// three veils of light that drift over each other
	SPECTRUM_TYPE_SCOPE,	// the sound itself, as an oscilloscope has it
	SPECTRUM_TYPE_COUNT
} SpectrumType;

typedef enum {
	SPECTRUM_COLOR_WHITE = 0,
	SPECTRUM_COLOR_BLUE,
	SPECTRUM_COLOR_PURPLE,
	SPECTRUM_COLOR_RAINBOW,
	SPECTRUM_COLOR_COVER, // two colours of the cover, the default
	SPECTRUM_COLOR_COUNT
} SpectrumColor;

void Spectrum_init(void);
/* Off the screen and out of memory. Does not present. */
void Spectrum_quitNoPresent(void);

void Spectrum_setPosition(int x, int y, int w, int h);
/* The next smaller width that its bars fill from the one end to the other. */
int Spectrum_fitWidth(int w);
/* What it stands on or is wrapped around, on the page; the foot of its place when it is
 * switched off, where the page then draws a line. */
int Spectrum_lineY(void);
/* How far the song is, as a place on the page; -1 for something without an end. */
void Spectrum_setPlayhead(int x);
/* The picture whose colours it takes; `id` names it, "" for none. */
void Spectrum_setCover(SDL_Surface* cover, const char* id);

/* The colour its first bars have, or will have once a new song's have come in: for what
 * belongs with it on the page. */
SDL_Color Spectrum_accent(void);

/* True while something moves: playing, or falling to rest after a pause. */
bool Spectrum_needsRefresh(void);
/* Listen, move and list the sprites. The owner of the page presents. */
void Spectrum_renderGPU_NoPresent(void);

/* How hard the bass hits just now, 0 to 1: up at once, down slowly. 0 while nothing is heard, or no shape is on. */
float Spectrum_pulse(void);

/* The user's own on/off, kept across runs. */
bool Spectrum_isVisible(void);
/* Not now (the page shows lyrics): leaves the user's choice alone. */
void Spectrum_setRenderSuppressed(bool suppressed);
/* How much of it shows while the page changes, 0..1. */
void Spectrum_setStrength(float strength);

/* L2: the next shape, after the last one off, then the first again. */
void Spectrum_cycleTypeNoPresent(void);
const char* Spectrum_getTypeName(void);
SpectrumColor Spectrum_getColor(void);
void Spectrum_setColor(SpectrumColor color);
const char* Spectrum_getColorName(void);

#endif
