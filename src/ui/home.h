#ifndef HOME_H
#define HOME_H

#include <stdbool.h>
#include <stdint.h>
#include <SDL2/SDL.h>

#include "platform/platform.h"
#include "nxui/app/ui_dock.h"

/* The page is entered: the card may have other music now. */
void Home_open(void);
/* The page the app opens with. */
UIDock* Home_dock(void);
/* The buttons. DOWN and UP go into the songs that come next, where there are some: A plays one, B leaves
 * them. All else is the dock's and comes back in `act`. True: paint the page again. */
bool Home_handleInput(RowListAction* act);
/* first_item_mode: a HomeFirst, what the card at the top is */
void Home_render(SDL_Surface* screen, StatusSign show_setting, const char* toast_message, uint32_t toast_time,
				 int first_item_mode);
/* The time on the first card. True: it has changed, present the sprites. */
bool Home_tick(void);
/* What takes the card a moment to read, for when the page is there already. True: paint it again. */
bool Home_loadMore(void);

#endif
