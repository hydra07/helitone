#include "folder.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "nxav/cue_sheet.h"
#include "player.h"

#define DEEPEST 32 /* a tree that goes on below that is not one somebody has made */

typedef enum { NOTHING,
			   FOLDER,
			   FILE_OF_SOMETHING } Kind;

/* The card's file system says at once what most of them are. */
static Kind kind_of(const char* folder, const struct dirent* entry, bool links) {
	char path[1024];
	struct stat info;
	if (entry->d_type == DT_DIR)
		return FOLDER;
	if (entry->d_type == DT_REG)
		return FILE_OF_SOMETHING;
	if (entry->d_type != DT_UNKNOWN && !(entry->d_type == DT_LNK && links))
		return NOTHING;
	if (snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name) >= (int)sizeof(path) || (links ? stat : lstat)(path, &info) != 0)
		return NOTHING;
	return S_ISDIR(info.st_mode) ? FOLDER : S_ISREG(info.st_mode) ? FILE_OF_SOMETHING
																  : NOTHING;
}

static int in_order(const void* a, const void* b) {
	const FolderEntry *one = a, *other = b;
	return one->is_folder != other->is_folder ? other->is_folder - one->is_folder : strcasecmp(one->name, other->name);
}

static FolderEntry* add(Folder* folder, int* room) {
	if (folder->count == *room) {
		FolderEntry* more = realloc(folder->entries, sizeof(*more) * (size_t)(*room ? *room * 2 : 32));
		if (!more)
			return NULL; /* what there is of it is better than nothing */
		folder->entries = more;
		*room = *room ? *room * 2 : 32;
	}
	return &folder->entries[folder->count++];
}

static void remove_file(Folder* folder, const char* name) {
	for (int i = 0; i < folder->count; i++)
		if (!folder->entries[i].is_folder && strcmp(folder->entries[i].name, name) == 0) {
			folder->entries[i] = folder->entries[--folder->count];
			return;
		}
}

/* The songs of an album in one file, in the place of that file */
static void add_album(Folder* folder, int* room, const char* path, const char* cue) {
	char whole[1024], name[sizeof(((FolderEntry*)0)->name)];
	CueSheet sheet;
	if (strlen(cue) > sizeof(name) - 16 || snprintf(whole, sizeof(whole), "%s/%s", path, cue) >= (int)sizeof(whole) || !CueSheet_read(&sheet, whole))
		return;
	const AudioFormat format = Player_detectFormat(sheet.file);
	const char* file = Folder_nameOf(sheet.file);
	bool there = false;
	for (int i = 0; i < folder->count; i++)
		there |= !folder->entries[i].is_folder && strcmp(folder->entries[i].name, file) == 0;
	if (there && format != AUDIO_FORMAT_UNKNOWN) { /* another .cue for the same file has nothing more to say */
		remove_file(folder, file);
		for (int i = 0; i < sheet.count; i++) {
			FolderEntry* entry = add(folder, room);
			if (!entry)
				break;
			*entry = (FolderEntry){.format = format};
			CueSheet_nameOf(&sheet, &sheet.tracks[i], name, sizeof(name) - strlen(cue) - 1);
			snprintf(entry->name, sizeof(entry->name), "%s/%s", cue, name);
		}
	}
	CueSheet_free(&sheet);
}

#define SHEETS_MOST 32

static int by_name(const void* a, const void* b) {
	return strcasecmp(a, b);
}

bool Folder_read(Folder* folder, const char* path, bool links) {
	char(*sheets)[sizeof(((FolderEntry*)0)->name)] = NULL;
	int room = 0, sheet_count = 0;
	*folder = (Folder){0};
	DIR* all = opendir(path);
	if (!all)
		return false;
	for (struct dirent* e; (e = readdir(all));) {
		const Kind kind = e->d_name[0] == '.' ? NOTHING : kind_of(path, e, links);
		if (kind == FILE_OF_SOMETHING && CueSheet_isOne(e->d_name)) {
			if (!sheets)
				sheets = malloc(SHEETS_MOST * sizeof(*sheets));
			if (sheets && sheet_count < SHEETS_MOST)
				snprintf(sheets[sheet_count++], sizeof(*sheets), "%s", e->d_name);
			continue;
		}
		const AudioFormat format = kind == FILE_OF_SOMETHING ? Player_detectFormat(e->d_name) : AUDIO_FORMAT_UNKNOWN;
		if (kind != FOLDER && format == AUDIO_FORMAT_UNKNOWN)
			continue;
		FolderEntry* entry = add(folder, &room);
		if (!entry)
			break;
		*entry = (FolderEntry){.is_folder = kind == FOLDER, .format = format};
		snprintf(entry->name, sizeof(entry->name), "%s", e->d_name);
		folder->folders += entry->is_folder;
	}
	closedir(all);
	if (sheet_count > 1)
		qsort(sheets, (size_t)sheet_count, sizeof(*sheets), by_name);
	for (int i = 0; i < sheet_count; i++)
		add_album(folder, &room, path, sheets[i]);
	free(sheets);
	if (folder->count)
		qsort(folder->entries, (size_t)folder->count, sizeof(folder->entries[0]), in_order);
	return true;
}

void Folder_free(Folder* folder) {
	free(folder->entries);
	*folder = (Folder){0};
}

bool Folder_isSong(const char* name) {
	return Player_detectFormat(name) != AUDIO_FORMAT_UNKNOWN;
}

void Folder_title(const char* name, char* title, size_t size) {
	name = Folder_nameOf(name);
	const char* ending = strrchr(name, '.');
	const int length = ending && ending != name ? (int)(ending - name) : (int)strlen(name);
	snprintf(title, size, "%.*s", length, name);
}

const char* Folder_nameOf(const char* path) {
	const char* slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

void Folder_above(const char* path, char* above, size_t size) {
	char cue[1024];
	int number;
	if (CueSheet_split(path, cue, sizeof(cue), &number))
		path = cue; /* it is no folder, though it is written like one */
	const char* slash = strrchr(path, '/');
	snprintf(above, size, "%.*s", slash ? (int)(slash - path) : 0, path);
}

static bool remove_below(const char* path, int depth) {
	struct stat info;
	if (lstat(path, &info) != 0 || depth > DEEPEST)
		return false;
	if (!S_ISDIR(info.st_mode)) /* also a link: what it leads to stays */
		return unlink(path) == 0;
	bool all_gone = true;
	DIR* all = opendir(path);
	for (struct dirent* e; all && (e = readdir(all));) {
		char below[1024];
		if (e->d_name[0] == '.' && (!e->d_name[1] || strcmp(e->d_name, "..") == 0))
			continue;
		all_gone &= snprintf(below, sizeof(below), "%s/%s", path, e->d_name) < (int)sizeof(below) && remove_below(below, depth + 1);
	}
	if (all)
		closedir(all);
	return rmdir(path) == 0 && all_gone;
}

bool Folder_remove(const char* path) {
	return remove_below(path, 0);
}
