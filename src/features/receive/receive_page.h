#ifndef RECEIVE_PAGE_H
#define RECEIVE_PAGE_H

#include "page.h"

#define RECEIVE_FOLDER "From a Phone" /* in the library, for what is sent while its first folder is open */

/* Songs from a phone or a computer in the same Wi-Fi: a code to scan, and what comes meanwhile. It listens as long as this
 * page is open. Into `folder`. `came`: how many files; NULL if nobody wants to know. */
PageEnd ReceivePage_run(SDL_Surface* screen, const char* folder, int* came);

#endif
