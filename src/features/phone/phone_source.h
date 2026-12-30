#ifndef PHONE_SOURCE_H
#define PHONE_SOURCE_H

#include <stdbool.h>
#include <stddef.h>

#include "nxlink/phone.h"
#include "playback/playback_service.h"

/* Music from a phone nearby (nxlink/phone.h) as one more source of the playback service: with its setting
 * on, this device can be found as a speaker while the app is open. What begins there is heard here
 * instead of what played; what is started here pauses the phone. */

bool PhoneSource_available(void); /* the pak has the receiver */
void PhoneSource_follow(void);	  /* the setting: starts or ends the receiver */
void PhoneSource_quit(void);

/* Once in every turn of a page, and of the dark screen. True: it has begun to play just now. */
bool PhoneSource_poll(void);

/* The page that was left for the phone's may have ended what it thought was its own: once more. */
void PhoneSource_hold(void);

/* PHONE_ASKS: who. An empty name: nobody asks. */
bool PhoneSource_asks(char* name, size_t size);
void PhoneSource_answer(bool yes); /* yes is remembered */

/* For the playback service */
void PhoneSource_stop(void* context);
bool PhoneSource_isActive(void* context);
void PhoneSource_command(const PlaybackCommand* command, void* context);

/* The song before this one and the one after it; "" when that is not known. A phone mostly tells of the
 * one that plays alone, so those that have been here are remembered. */
void PhoneSource_around(char* before, char* after, size_t size);

#endif
