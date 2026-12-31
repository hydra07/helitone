#ifndef PLAYLIST_FILE_H
#define PLAYLIST_FILE_H

#include <stdbool.h>
#include <stddef.h>

#include "queue.h"

/* The user's playlists: files in the common format (.m3u), one for each, which other players read as well. A song that
 * is not on the card (any more) is passed over and stays in its file; one from the net (core/online_song.h) is always
 * there. */
#define PLAYLIST_FOLDER APP_DATA "/playlists"
#define PLAYLISTS_MOST 100

typedef struct {
	char name[128];
	char path[512];
	int songs; /* also those that are passed over */
} Playlist;

/* All of them by name; how many */
int Playlist_list(Playlist* lists, int most);
/* An empty one. False: there is one with that name, or it cannot be a file's. */
bool Playlist_make(const char* name, char* path, size_t size);
bool Playlist_isName(const char* name);
bool Playlist_rename(const char* path, const char* name);
bool Playlist_delete(const char* path);

int Playlist_read(const char* path, QueueSong* songs, int most);
/* At its end, those that are not in it yet: how many that were. -1: it cannot be written. */
int Playlist_add(const char* path, const QueueSong* songs, int count);
/* `index` as Playlist_read counts them */
bool Playlist_remove(const char* path, int index);
/* A list that is made of these and nothing else. The card is left alone when it is that one already. */
bool Playlist_set(const char* path, const QueueSong* songs, int count);

#endif
