#ifndef __MODULE_SETTINGS_H__
#define __MODULE_SETTINGS_H__

#include <SDL2/SDL.h>
#include "page.h"

// Run the settings module
// Handles: Settings menu, About screen, app updates
PageEnd SettingsModule_run(SDL_Surface* screen);

#endif
