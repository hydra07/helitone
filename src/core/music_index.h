#ifndef MUSIC_INDEX_H
#define MUSIC_INDEX_H

#include <stdbool.h>
#include <stdint.h>

/* All songs on the card by what their tags say: their albums, artists and genres. Tags are read once and kept in a file; after
 * that only files that are new or have changed are opened. An index never changes once it is made: another one takes its
 * place. Names are in order as a phone book has them, without accents and "The", Chinese ones by how they are read. */
typedef struct {
	const char *path, *title, *artist, *album, *owner /* of the album, where it says so */, *genre;
	int track, disc, year;
	int64_t size, changed; /* of the file */
} MusicSong;

typedef struct {
	const char* title;		/* "": songs that lie about without one */
	const char* artist;		/* "": several */
	int year, first, count; /* of by_album */
	int64_t added;			/* when its newest file came */
} MusicAlbum;

typedef struct {
	const char* name;
	int first, count; /* of by_artist or by_genre: album after album */
	int albums;
} MusicGroup;

typedef struct {
	MusicSong* songs;
	MusicAlbum* albums;
	MusicGroup *artists, *genres;
	int song_count, album_count, artist_count, genre_count;
	int *by_title, *by_album, *by_artist, *by_genre; /* songs */
	int* album_of;									 /* of each song */
	int* newest;									 /* albums, the last one that came first */
	struct MusicBlock* blocks;
} MusicIndex;

/* What the file has; NULL: there is none, or it is none. */
MusicIndex* MusicIndex_read(const char* file);
/* What is on the card now. `before` may be NULL; whatever it knows is not read again. *done counts the songs. NULL: *stop, or
 * there is no memory. For a thread. */
MusicIndex* MusicIndex_look(const MusicIndex* before, const char* folder, volatile bool* stop, volatile int* done);
bool MusicIndex_same(const MusicIndex* a, const MusicIndex* b);
bool MusicIndex_keep(const MusicIndex* index, const char* file);
void MusicIndex_free(MusicIndex* index);

/* What a name stands under in a list: 'a' to 'z', or '#' */
char MusicIndex_initial(const char* name);

#endif
