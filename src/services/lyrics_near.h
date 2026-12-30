#ifndef LYRICS_NEAR_H
#define LYRICS_NEAR_H

#include <stdbool.h>
#include <stddef.h>

/* The files with words that lie near a song and may be its own. People name them in many ways: like the song's file, by its
 * title, with the singer before or behind it, with a track number or without; and put them beside the song or into a folder
 * of their own there. */
#define LYRICS_NEAR_MOST 4

typedef struct {
	char path[600];
	int fits; /* 100: called like the song's file. Less: called like the song */
} LyricsNear;

/* The best ones first. Reads the folder only when none is called like the song's file. */
int LyricsNear_find(const char* song, const char* artist, const char* title, LyricsNear* files, int most);

/* The letters of a name that count: no case, no signs, no spaces, no number of the track, nothing in brackets.
 * Returns how many bytes. */
size_t LyricsNear_key(const char* name, char* out, size_t size);

#endif
