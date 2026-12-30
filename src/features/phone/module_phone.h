#ifndef MODULE_PHONE_H
#define MODULE_PHONE_H

#include <SDL2/SDL.h>
#include <stdbool.h>

#include "page.h"

/* What a phone plays: the page of everything that plays, with the phone's song on it. */
PageEnd PhoneModule_run(SDL_Surface* screen);

/* A phone has begun to play: the page that is open is left for this one. Set by common/page.c. */
void PhoneModule_wish(void);
bool PhoneModule_wishes(void);
bool PhoneModule_takeWish(void);

#endif
