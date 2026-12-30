#ifndef HELITONE_UI_RADIO_H
#define HELITONE_UI_RADIO_H

#include <SDL2/SDL.h>
#include <stdbool.h>

#include "platform/platform.h"

/* What the pages of the radio look like; module_radio.c has their buttons, and paints one of them when something about
 * it has changed. What moves on them moves by itself (nxui/app/ui_sprites.h). `first`: how far a list is scrolled. */

void RadioUI_stations(SDL_Surface* screen, StatusSign sign, int selected, int* first); /* the user's own */

/* What is on the air, on the player's page. `selected` runs ahead of what is heard while somebody goes through the
 * stations. */
void RadioUI_onAir(SDL_Surface* screen, StatusSign sign, int selected);
bool RadioUI_changed(void); /* the stream or the song says something else since */

/* ---- finding others */
void RadioUI_countries(SDL_Surface* screen, StatusSign sign);
RowList* RadioUI_countryRows(void); /* the rows of that page, which take the buttons themselves */
/* Those of a country: `order` says which of them is where */
void RadioUI_country(SDL_Surface* screen, StatusSign sign, const char* code, const int* order, int count, int selected, int* first);
void RadioUI_waiting(SDL_Surface* screen, StatusSign sign, bool for_stations); /* either page before it is there */

void RadioUI_help(SDL_Surface* screen, StatusSign sign, int* first); /* how to write the user's own list */

#endif
