#ifndef COVERS_H
#define COVERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct SDL_Surface;

/*
 * Covers of what is on the SD card: a folder, a song, an .m3u playlist, or a picture itself
 * (the artwork of a podcast or a video, which is kept as a file).
 *
 * A background thread finds and decodes them, the latest question first, so
 * moving through a list never waits for the card. Answers stay in a small
 * memory cache; nothing is written to the card.
 *   - a song: the picture in its tags, else its folder's image file;
 *   - a folder: cover.jpg, folder.jpg, ... , else the picture of its first song,
 *     else the cover of its first subfolder;
 *   - a playlist: up to four different covers of its first songs, as a mosaic.
 */
typedef struct {
	struct SDL_Surface* image; /* square, corners cut; NULL when there is none */
	uint64_t image_id;		   /* the same picture has the same id in every file; 0 = none */
	char title[256];		   /* of a song, "" without tags */
	char artist[256];
	int songs; /* directly in a folder */
	int folders;
} CoverInfo;

/* UI thread only. What is known about `path`, with its cover `size` pixels wide and
 * corners of `radius`; NULL until the thread has looked. Valid until the next call. */
const CoverInfo* Covers_look(const char* path, int size, int radius);
/* UI thread only. The same without asking for it: NULL when it is not at hand. */
const CoverInfo* Covers_known(const char* path, int size, int radius);
/* UI thread only. The song's title and artist, when Covers_look has already read its
 * tags; false, with both as they were, when it has not or there are none. */
bool Covers_names(const char* path, char* title, size_t title_size, char* artist, size_t artist_size);
/* True once for each answer that came in since the last call: redraw. */
bool Covers_poll(void);
/* Files changed: ask again. */
void Covers_forget(void);
/* This one did: a picture has been downloaded. */
void Covers_forgetFile(const char* path);
/* No work while the screen is off. */
void Covers_setAudioOnly(bool audio_only);
void Covers_quit(void);

#endif
