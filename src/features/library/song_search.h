#ifndef __SONG_SEARCH_H__
#define __SONG_SEARCH_H__

#include <stdbool.h>
#include <stddef.h>

#include "nxui/app/ui_media_rows.h"

/* The songs on the card, found by their names and those of their folders, whatever accents were
 * typed. A thread goes through the folders; until it is back the songs of the last time are good. */
void SongSearch_begin(const char* root);
bool SongSearch_changed(void); /* true once: there are others now */
bool SongSearch_isLooking(void);

/* While somebody types: lines like "Name · Folder", the best first; how many */
int SongSearch_offer(const char* words, const char** lines, int most);
/* The song of such a line; NULL when the words are only words */
const char* SongSearch_chosen(const char* words);

/* All that go with the words, the best first; *list (NULL at first, to be freed) has their numbers,
 * which are good until SongSearch_changed. */
int SongSearch_find(const char* words, int** list);
const char* SongSearch_path(int song);
void SongSearch_row(int song, UIMediaRow* row);

#endif
