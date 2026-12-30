#ifndef FOLDER_H
#define FOLDER_H

#include <stdbool.h>
#include <stddef.h>

#include "nxav/audio_format.h"

/* What is in a folder of the card, as far as it can be opened or played: the folders first, then the songs, each by name
 * without regard to capitals. What begins with a dot is left out. An album in one file with a .cue beside it is not there
 * itself, but its songs are: "Album.cue/03 Name.ape" (nxav/cue_sheet.h). */
typedef struct {
	char name[256];
	bool is_folder;
	AudioFormat format; /* of a song */
} FolderEntry;

typedef struct {
	FolderEntry* entries;
	int count, folders; /* so many of them are folders */
} Folder;

/* `links`: symbolic links count as what they lead to; else they are left out, for one that goes through all below a
 * folder would never come to an end. False: it cannot be read, and there is nothing in it. */
bool Folder_read(Folder* folder, const char* path, bool links);
void Folder_free(Folder* folder);

bool Folder_isSong(const char* name);
/* A song's name without the ending of its file, and without the .cue it is in */
void Folder_title(const char* name, char* title, size_t size);
/* The folder something is in, and what it is called there */
void Folder_above(const char* path, char* above, size_t size);
const char* Folder_nameOf(const char* path);
/* All of it, with everything below; also a single file. False: something is still there. */
bool Folder_remove(const char* path);

#endif
