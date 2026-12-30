#include "music_icons.h"

static const char* const names[ICON_COUNT] = {"folder", "music", "list-music", "audio-waveform", "circle-check", "download"};
static SDL_Surface* pictures[ICON_COUNT][2]; /* white, black */

void Icons_init(void) {
	for (int i = 0; i < ICON_COUNT; i++)
		if (!pictures[i][0])
			(void)UIGlyphs_loadPair(names[i], &pictures[i][1], &pictures[i][0]);
	UIGlyphs_init();
}

void Icons_quit(void) {
	for (int i = 0; i < ICON_COUNT * 2; i++) {
		SDL_Surface** picture = &pictures[i / 2][i % 2];
		SDL_FreeSurface(*picture);
		*picture = NULL;
	}
	UIGlyphs_quit();
}

SDL_Surface* Icon_get(MusicIcon icon, bool black) {
	return pictures[icon][black];
}
