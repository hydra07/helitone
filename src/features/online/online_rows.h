#ifndef ONLINE_ROWS_H
#define ONLINE_ROWS_H

#include <SDL2/SDL.h>
#include <stdbool.h>

#include "online.h"
#include "platform/platform.h"
#include "nxui/app/ui_media_rows.h"

/* An online song in a list, and what can be done with it there: the same on every page that has some. */
void OnlineRows_row(const OnlineItem* item, UIMediaRow* row);

/* X in such a list downloads the song to the card, or not after all; what it did, or NULL. */
const char* OnlineRows_keep(const char* path);
/* The hint strip for it, which says what X does just now; `search` is what Y is called there. */
char** OnlineRows_hints(const char* path, char* search);
/* True when a row would say something else now: one is on its way, or has come. */
bool OnlineRows_poll(void);

#define ONLINE_CTX_FIRST 700 /* ids of the menu's lines, up to 709 */
/* Adds what a menu has for the song with this path */
void OnlineRows_menu(const char* path, MenuItem* items, int* count, int most);
/* True: the line was one of those. *say: what the page is to say about it, or NULL.
 * Another page may have been over this one: it has to be painted again. */
bool OnlineRows_chosen(SDL_Surface* screen, const char* path, int context_id, const char** say);

#endif
