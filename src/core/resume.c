#include "resume.h"

#include <pthread.h>
#include <unistd.h>

#define PLACE_FILE APP_DATA "/resume.cfg"

static ResumePlace now;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;	  /* for `now`: never held while the card is written */
static pthread_mutex_t file_lock = PTHREAD_MUTEX_INITIALIZER; /* one writes at a time, and the last one is the latest */

/* The lines of the file: a word and a value */
static const struct {
	const char* word;
	size_t at, size; /* size 0: a number */
} lines[] = {{"type", offsetof(ResumePlace, kind), 0},
			 {"folder_path", offsetof(ResumePlace, folder), sizeof(now.folder)},
			 {"playlist_path", offsetof(ResumePlace, playlist), sizeof(now.playlist)},
			 {"track_path", offsetof(ResumePlace, path), sizeof(now.path)},
			 {"track_name", offsetof(ResumePlace, name), sizeof(now.name)},
			 {"track_index", offsetof(ResumePlace, index), 0},
			 {"position_ms", offsetof(ResumePlace, position_ms), 0}};
#define LINES (sizeof(lines) / sizeof(lines[0]))

static void read_file(ResumePlace* place) {
	char line[700];
	*place = (ResumePlace){0};
	FILE* f = fopen(PLACE_FILE, "r");
	while (f && fgets(line, sizeof(line), f)) {
		char* value = strchr(line, '=');
		if (!value)
			continue;
		*value++ = '\0';
		value[strcspn(value, "\r\n")] = '\0';
		for (size_t i = 0; i < LINES; i++) {
			char* to = (char*)place + lines[i].at;
			if (strcmp(line, lines[i].word) != 0)
				continue;
			if (lines[i].size)
				snprintf(to, lines[i].size, "%s", value);
			else
				*(int*)(void*)to = atoi(value);
		}
	}
	if (f)
		fclose(f);
	if (!place->path[0] || (place->kind != RESUME_FOLDER && place->kind != RESUME_PLAYLIST))
		*place = (ResumePlace){0};
}

static void write_down(void) {
	pthread_mutex_lock(&file_lock);
	pthread_mutex_lock(&lock);
	const ResumePlace place = now;
	pthread_mutex_unlock(&lock);
	Folder_make(APP_DATA);
	FILE* f = fopen(PLACE_FILE ".new", "w");
	bool fine = f != NULL;
	for (size_t i = 0; f && i < LINES; i++) {
		const char* from = (const char*)&place + lines[i].at;
		fine &= (lines[i].size ? fprintf(f, "%s=%s\n", lines[i].word, from) : fprintf(f, "%s=%d\n", lines[i].word, *(const int*)(const void*)from)) > 0;
	}
	if (f)
		fine &= fclose(f) == 0;
	if (!fine || rename(PLACE_FILE ".new", PLACE_FILE) != 0)
		unlink(PLACE_FILE ".new");
	pthread_mutex_unlock(&file_lock);
}

void Resume_open(const ResumePlace* given_back) {
	ResumePlace place;
	if (Resume_isGivenAway())
		place = *given_back;
	else
		read_file(&place);
	pthread_mutex_lock(&lock);
	now = place;
	pthread_mutex_unlock(&lock);
}

bool Resume_place(ResumePlace* place) {
	pthread_mutex_lock(&lock);
	const bool there = now.kind != RESUME_NOTHING;
	if (there)
		*place = now;
	pthread_mutex_unlock(&lock);
	return there;
}

void Resume_keep(const ResumePlace* place) {
	pthread_mutex_lock(&lock);
	now = *place;
	pthread_mutex_unlock(&lock);
	write_down();
}

void Resume_moved(int position_ms) {
	pthread_mutex_lock(&lock);
	const bool there = now.kind != RESUME_NOTHING;
	now.position_ms = there ? position_ms : 0;
	pthread_mutex_unlock(&lock);
	if (there)
		write_down();
}

void Resume_forget(void) {
	Resume_keep(&(ResumePlace){0});
}

void Resume_giveAway(void) {
	pthread_mutex_lock(&file_lock);
	unlink(PLACE_FILE);
	pthread_mutex_unlock(&file_lock);
}

bool Resume_isGivenAway(void) {
	return access(PLACE_FILE, F_OK) != 0;
}
