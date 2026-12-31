#ifndef HELITONE_PLATFORM_H
#define HELITONE_PLATFORM_H

/* What the app stands on: nx-ui's own base (nxui/base.h), and here the few things it needs besides. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nxui/base.h"

/* Where things are kept; other places in tests */
#ifndef CARD_PATH
#define CARD_PATH "/mnt/SDCARD"
#endif
#define SHARED_PATH CARD_PATH "/.userdata/shared"

/* The name it is shown with is APP_NAME, from build.toml. */
/* The program beside the app that knows the system (bridge/ in the workspace) */
#ifndef BRIDGE_PATH
#define BRIDGE_PATH "./nx-bridge"
#endif

/* What the app keeps on the card, and what only until the device is switched off */
#define APP_DATA SHARED_PATH "/helitone"
#define APP_TMP "/tmp/helitone"

#define Log_error(...) fprintf(stderr, __VA_ARGS__)
#define Log_info(...) fprintf(stderr, __VA_ARGS__)

#define TOAST_DURATION 3000

/* ------------------------------------------------------------- how the sound goes out */

void Output_open(void);
void Output_close(void);
OutputKind Output_kind(void);
static inline bool Output_isUsb(void) {
	return Output_kind() == OUTPUT_USB;
}
static inline bool Output_isBluetooth(void) {
	return Output_kind() == OUTPUT_BLUETOOTH;
}
/* Another program has the device open at the moment: the system's own player. */
bool Output_isTaken(void);
/* The rate to open the device with for sound of this one: the same if it takes it, else the nearest of its family. */
int Output_rateFor(int hz);
/* Called by Output_poll, once after each change of the way or of what it takes */
void Output_onChange(void (*changed)(int kind));
bool Output_poll(void);

int Volume_music(void);
void Volume_apply(void); /* the device as loud as it is set */
void Volume_mute(void);	 /* silent, whatever is set */

/* ------------------------------------------------------------- power */

/* Once in every pass of a loop: the power button (a press: sleep; held: off), and the time after which a device nobody
 * touches goes to sleep. The two are called around a sleep. *dirty: the page has to be painted again. True: it slept. */
bool Power_tick(bool* dirty, void (*before)(void), void (*after)(void));
void Power_allowSleep(bool on);
/* It may not go to sleep by itself now. */
bool Power_staysAwake(void);
void Power_restart(void); /* as if somebody had just pressed something */
void Power_sleep(void);
void Power_off(void); /* does not come back */
void Power_light(bool on);
static inline bool Screen_isElsewhere(void) {
	return System_now().elsewhere;
}

/* ------------------------------------------------------------- small things */

/* A picture in any format SDL_image knows, as ARGB8888; NULL. Slow ones are refused before they are read. */
#define PICTURE_SIDE_MOST 4096
SDL_Surface* Picture_load(const char* path);
/* The same of one in memory, in whatever format it comes. A JPEG is read by ourselves where the system's library cannot (NextUI on Anbernic's handhelds). */
SDL_Surface* Picture_read(const void* data, size_t size);
bool Picture_sizeOf(const char* path, int* w, int* h); /* out of its first bytes */
bool Picture_sizeOfFile(FILE* file, int* w, int* h);
bool Picture_isTooLarge(const char* path, int side);

/* The country the clock is set to, "VN". False: nobody knows. */
bool Country_code(char* code, size_t size);

/* The file at `path` is what `url` had within the last day, or it is fetched now; an old one is better than none. 0, or
 * -1: there is nothing. Waits for the net. */
int Kept_fetch(const char* url, const char* path, bool force, volatile bool* should_stop, volatile int* progress);

void Folder_make(const char* path); /* and those above it */
/* Of files that were fetched and can be again: how many bytes they are, and all of them away. *stop ends it: -1 */
long Folder_bytes(const char* path, volatile bool* stop);
void Folder_empty(const char* path);
char* File_read(const char* path, size_t most);									/* a text, to be freed, in UTF-8 whatever it was; NULL: it is not there, empty, or longer */
bool File_write(const char* path, const char* text);							/* something that can be had again */
bool File_fetch(const char* url, const char* path, volatile bool* should_stop); /* from the net; the same */
/* Whatever is written is there whole, or it is still the old one: it is written beside that, and then takes its place.
 * `to_keep`: what the user has made. It is on the card before the old one goes, so that one of them is there also when the
 * battery ends just then; whatever can be had again is not worth the wait. False: it could not be written. */
FILE* File_begin(const char* path);
bool File_end(FILE* file, const char* path, bool to_keep);
unsigned Small_hash(const char* text);
void Small_time(char* out, size_t size, int seconds); /* 4:05, 1:02:03 */
void Splash_show(const char* name);

static inline int clamp(int value, int least, int most) {
	return value < least ? least : value > most ? most
												: value;
}

#endif
