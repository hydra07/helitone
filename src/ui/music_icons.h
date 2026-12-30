#ifndef MUSIC_ICONS_H
#define MUSIC_ICONS_H

#include <SDL2/SDL.h>
#include <stdbool.h>

#include "nxui/app/ui_glyphs.h"

/* The pictures in front of rows, from nx-ui's set (UIGlyphs_loadPair). What the players draw is a UIGlyph. */
typedef enum {
	ICON_FOLDER,
	ICON_SONG, /* of any format: which one it is stands at the end of the row */
	ICON_LIST,
	ICON_NOW,  /* it plays */
	ICON_DONE, /* heard to its end */
	ICON_SAVED,
	ICON_COUNT
} MusicIcon;

void Icons_init(void);
void Icons_quit(void);
/* Black for a light ground, else white; not to be freed. NULL: it is not there. */
SDL_Surface* Icon_get(MusicIcon icon, bool black);

#endif
