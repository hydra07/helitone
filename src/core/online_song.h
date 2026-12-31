#ifndef ONLINE_SONG_H
#define ONLINE_SONG_H

#include <stdbool.h>
#include <stddef.h>

/* A song that is not on the card has a path as well, so that playlists, the queue and the place to
 * go on from need not know of it: "yt:Name<tab>Singer [id]", which is all there is to say about it.
 * Of what somebody has put on a channel the singer is not known: "yt:Name<tab>@Channel [id]".
 * It ends like the files yt-dlp makes ("Name [id].m4a"), whose picture is found the same way.
 * One of SoundCloud is "sc:Name<tab>Singer [number picture]", for its picture does not follow from the number. */
#define ONLINE_SONG_ID 20 /* YouTube's 11 letters, or "sc-" and a number: no two songs have the same one */

bool OnlineSong_is(const char* path);
/* False: it would not fit. `singer` may be ""; `sings`: else it is only a channel. */
bool OnlineSong_path(char* path, size_t size, const char* id, const char* name, const char* singer, bool sings);
/* The same with its picture there, of SoundCloud (nxapi/soundcloud.h) */
bool OnlineSong_pathWith(char* path, size_t size, const char* id, const char* name, const char* singer, bool sings, const char* picture);
bool OnlineSong_id(const char* path, char id[ONLINE_SONG_ID]);
/* SoundCloud's number in an id; NULL: it is YouTube's. */
const char* OnlineSong_cloud(const char* id);
void OnlineSong_picture(const char* path, char* picture, size_t size); /* "": it says none */
/* Of its singer, or the channel; `singer` may be NULL. */
void OnlineSong_names(const char* path, char* name, size_t name_size, char* singer, size_t singer_size);

/* What it is called as a file on the card: "Singer - Name" */
void OnlineSong_fileName(const char* path, char* name, size_t size);

/* What to look for its words by (nxapi/song_name.h). `singer`: the first of them; "" for a channel. */
void OnlineSong_forLyrics(const char* path, char* name, size_t name_size, char* singer, size_t singer_size);

#endif
