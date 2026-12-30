#ifndef THUMBS_H
#define THUMBS_H

#include <stdbool.h>

struct SDL_Surface;

/*
 * Pictures of what comes from the network: shows, channels, videos. Each of them has a file
 * on the card, to which it is fetched once; the cover service (covers.h) then has it like
 * any other cover. The network, the card and the decoder all have threads of their own, so
 * a page only asks, every time it is painted, and is painted again when something came.
 *
 * All of it is for the UI thread.
 */

/* The picture in the file `path`, `size` wide with corners of `radius`; NULL while it is
 * looked for, and when there is none. A missing file is fetched from `url`, if there is
 * one. Valid until the next call. */
struct SDL_Surface* Thumbs_look(const char* path, const char* url, int size, int radius);
/* The same for something with a second best picture, asked for once the first is known to
 * be missing. */
struct SDL_Surface* Thumbs_lookEither(const char* path, const char* url, const char* other_path,
									  const char* other_url, int size, int radius);
/* Fetches the file unless it is there: for a page that shows it by other means. */
void Thumbs_want(const char* path, const char* url);
/* It is on its way: worth waiting for, instead of showing something else for a moment. */
bool Thumbs_isComing(const char* path);
/* True when a picture came in since the last call (Covers_poll included): redraw. */
bool Thumbs_poll(void);
/* What could not be fetched gets another chance: a page is opened, or refreshed. */
void Thumbs_retry(void);
/* No work while the screen is off. */
void Thumbs_setAudioOnly(bool audio_only);
void Thumbs_quit(void);

#endif
