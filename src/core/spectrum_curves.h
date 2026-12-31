#ifndef SPECTRUM_CURVES_H
#define SPECTRUM_CURVES_H

#include <SDL2/SDL.h>
#include <stdbool.h>

#include "nxav/sound_ear.h"

/* The visualizers that are curves and light and not a row of bars: Line, Mirror, Aurora and Scope. Each of them is drawn by the GPU
 * (Curves_list), and painted pixel by pixel where that cannot be had. */

typedef struct {
	float r, g, b;
} SpectrumColour;

typedef enum { CURVE_LINE,
			   CURVE_MIRROR,
			   CURVE_VEILS,
			   CURVE_SCOPE } CurveKind;

typedef struct {
	CurveKind kind;
	int w, h;
	int heard;	   /* so many columns are behind the place of the song: they have their colour, the others are white and fainter */
	float seconds; /* of the clock, for what drifts by itself */
	const SoundBar* bars;
	int bar_count;
	const float* trace;					  /* SOUND_EAR_POINTS, for the scope */
	SpectrumColour (*colour_at)(float t); /* 0 to 1 from left to right */
} Curves;

/* False: this GPU cannot; nothing was added */
bool Curves_list(const Curves* c, int x, int y, Uint8 alpha);
/* Into a picture of w by h (ARGB) */
void Curves_paint(const Curves* c, SDL_Surface* picture);

#endif
