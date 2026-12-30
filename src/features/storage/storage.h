#ifndef STORAGE_H
#define STORAGE_H
#include <stdbool.h>

typedef enum {
	STORAGE_YOUTUBE = 0,
	STORAGE_PODCAST,
	STORAGE_MUSIC,
	STORAGE_COUNT
} StorageCategory;

const char* Storage_name(StorageCategory category);
long Storage_size(StorageCategory category);
void Storage_refreshSizes(void);
/* Pause optional SD-card scans; keep a pending refresh resumable on wake. */
void Storage_setAudioOnly(bool audio_only);
bool Storage_pollSizes(void);
long Storage_cachedSize(StorageCategory category);
void Storage_formatSize(long bytes, char* out, int n);
// Deletes only the category's fixed root directory contents, never the root.
int Storage_clear(StorageCategory category);

#endif
