#ifndef UI_APP_THEME_H
#define UI_APP_THEME_H

#include <SDL2/SDL.h>

#include "platform/platform.h"
#include "music_icons.h"
#include "playback/playback_types.h"
#include "nxui/app/ui_shell.h"

/*
 * this app on nx-ui's app layer: the shell and media renderers live in
 * the libraries (nxui/app); this adds the policy they read and the
 * music-only chrome. Any nx-ui app function can be replaced by defining it
 * here (they are weak).
 */

/* Hands the settings, the pages and the playback service to the kit (UIHost). Call
 * once at startup, before the first frame. */
void UIAppTheme_installHost(void);

/* Music's optional USB DAC header. Default output does not use this chrome. `free_right` pixels stay
 * free beside the device's own signs; returns how much of the row those take at its right end. */
int UIApp_drawDacHeader(SDL_Surface* screen, const char* format,
						const char* counter, const PlaybackSnapshot* playback,
						StatusSign show_setting, int content_top, int free_right);

#endif
