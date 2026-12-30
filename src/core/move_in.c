#include "move_in.h"

#include <dirent.h>
#include <unistd.h>

#include "platform/platform.h"

#define THEIRS SHARED_PATH "/music-player"
#define LARGEST (1 << 20)

/* What is only good for a while, or for their program */
static bool is_left_behind(const char* name) {
	const char* ending = strrchr(name, '.');
	return name[0] == '.' || (ending && strcmp(ending, ".lock") == 0) || strcmp(name, "charts.json") == 0 || strcmp(name, "continue_listening.json") == 0;
}

static bool copy(const char* from, const char* to) {
	char there[768], here[768];
	size_t size = 0;
	snprintf(there, sizeof(there), THEIRS "/%s", from);
	snprintf(here, sizeof(here), APP_DATA "/%s", to);
	FILE *in = fopen(there, "rb"), *out = NULL;
	char* all = in ? malloc(LARGEST) : NULL;
	if (all)
		size = fread(all, 1, LARGEST, in);
	const bool whole = size && fgetc(in) == EOF && !ferror(in);
	if (whole && (out = fopen(here, "wb"))) {
		const bool fine = fwrite(all, 1, size, out) == size;
		if (fclose(out) != 0 || !fine) { /* half of a list is worse than none */
			unlink(here);
			out = NULL;
		}
	}
	free(all);
	if (in)
		fclose(in);
	return out;
}

/* The files of a folder, and with `deeper` those of the folders in it */
static void copy_folder(const char* name, bool deeper) {
	char path[768];
	snprintf(path, sizeof(path), THEIRS "/%s", name);
	DIR* folder = opendir(path);
	if (!folder)
		return;
	snprintf(path, sizeof(path), APP_DATA "/%s", name);
	Folder_make(path);
	for (struct dirent* e; (e = readdir(folder));) {
		if (is_left_behind(e->d_name) || snprintf(path, sizeof(path), "%s/%s", name, e->d_name) >= (int)sizeof(path))
			continue;
		if (e->d_type != DT_DIR)
			(void)copy(path, path);
		else if (deeper)
			copy_folder(path, false);
	}
	closedir(folder);
}

void MoveIn_once(void) {
	static const struct {
		const char *from, *to;
	} files[] = {{"nx-music-resume.cfg", "resume.cfg"}, {"nx-music-online.txt", "online.txt"}, {"nx-music-begun.txt", "begun.txt"}, {"nx-music-phones.txt", "phones.txt"}, {"searches-music", "searches-music"}, {"searches-podcasts", "searches-podcasts"}, {"radio/stations.txt", "radio/stations.txt"}};
	if (access(APP_DATA, F_OK) == 0)
		return;
	Folder_make(APP_DATA "/radio");
	if (access(THEIRS, F_OK) != 0)
		return;
	if (!copy("nx-music.cfg", "settings.cfg"))
		(void)copy("settings.cfg", "settings.cfg");
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++)
		(void)copy(files[i].from, files[i].to);
	copy_folder("playlists", false);
	copy_folder("podcast", true);
	copy_folder("ytpodcast", false);
}
