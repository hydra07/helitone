#include "captions.h"
#include "platform/platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "lyrics.h"
#include "nxapi/youtube_choices.h"

typedef struct {
	char id[48], language[8], file[96];
	bool saved;
} Captions;

bool Captions_save(const YtFilm* film, const char* language, const char* file, volatile bool* stop) {
	const YtWords* words = Yt_wordsFor(film, language);
	return words && Yt_saveWords(words, file, stop);
}

static void ask(void* data, volatile bool* stop) {
	Captions* c = data;
	YtFilm* film = Yt_film(c->id, stop);
	(void)mkdir(APP_TMP, 0755);
	c->saved = film && Captions_save(film, c->language, c->file, stop);
	Yt_freeFilm(film);
}

Job* Captions_ask(const char* video_id, const char* language) {
	Captions* c = calloc(1, sizeof(*c));
	if (!c)
		return NULL;
	snprintf(c->id, sizeof(c->id), "%s", video_id);
	snprintf(c->language, sizeof(c->language), "%s", language);
	snprintf(c->file, sizeof(c->file), APP_TMP "/%s.srt", video_id);
	return Job_start(ask, c, free);
}

bool Captions_take(Job** job) {
	if (!*job || !Job_done(*job))
		return false;
	Captions* c = Job_take(job);
	if (c->saved)
		(void)Lyrics_ofFilm(c->file);
	free(c);
	return true;
}

bool Captions_wait(const Job* job) {
	return job != NULL;
}
