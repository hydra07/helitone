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

/* While somebody types: lines like "Name · Folder", and the songs they stand for, the best first; how many. A wrong letter, words written
 * together and first letters alone will do. Good until SongSearch_changed. */
int SongSearch_offer(const char* words, const char** lines, const char** paths, int most);
/* The song of such a line that was kept from another day; NULL when the words are only words */
const char* SongSearch_chosen(const char* words);

/* All that go with the words, the best first; *list (NULL at first, to be freed) has their numbers,
 * which are good until SongSearch_changed. */
int SongSearch_find(const char* words, int** list);
/* False: it is a guess, for the only word is somewhere inside of one of its words ("lac" in "FLAC"), or has another letter. */
bool SongSearch_fitsWell(int song, const char* words);
const char* SongSearch_path(int song);
void SongSearch_row(int song, UIMediaRow* row);

#endif
