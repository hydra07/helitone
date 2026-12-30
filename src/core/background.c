#include "background.h"
#include "nxav/cue_sheet.h"

#define TAKE_MS 4000
#define PREPARE_MS 9000 /* the one that is there ends, and the next one starts and opens the song: 0.8 s on a Brick */

static char prepared[sizeof(((ResumePlace*)0)->path)]; /* the song it has open */

/* The words of a song in such a line: where they are kept here. `size` 0: a number */
static const struct {
	const char* word;
	size_t at, size;
} words[] = {{"kind", offsetof(ResumePlace, kind), 0},
			 {"folder", offsetof(ResumePlace, folder), sizeof(((ResumePlace*)0)->folder)},
			 {"playlist", offsetof(ResumePlace, playlist), sizeof(((ResumePlace*)0)->playlist)},
			 {"path", offsetof(ResumePlace, path), sizeof(((ResumePlace*)0)->path)},
			 {"name", offsetof(ResumePlace, name), sizeof(((ResumePlace*)0)->name)},
			 {"index", offsetof(ResumePlace, index), 0},
			 {"position", offsetof(ResumePlace, position_ms), 0}};
#define WORDS (sizeof(words) / sizeof(words[0]))

bool Background_available(void) {
	return System_can("keep");
}

bool Background_knows(AudioFormat format, const char* path) {
	char cue[1024];
	int number;
	if (CueSheet_split(path, cue, sizeof(cue), &number))
		return false;
	return format != AUDIO_FORMAT_ALAC && format != AUDIO_FORMAT_AIFF && format != AUDIO_FORMAT_APE && format != AUDIO_FORMAT_DSD;
}

bool Background_takeBack(BackgroundPlay* play, bool plays_here) {
	char line[6000], what[16];
	const bool ours = Resume_isGivenAway(); /* it was this app that has started it */
	memset(play, 0, sizeof(*play));
	if (!Background_available() || (!plays_here && !ours) ||
		!System_kept(!plays_here ? "kept place" : ours ? "kept mine"
													   : "kept",
					 TAKE_MS, line, sizeof(line)))
		return false;
	(void)System_word(line, "what", what, sizeof(what));
	for (size_t i = 0; i < WORDS; i++) {
		char* to = (char*)&play->place + words[i].at;
		if (words[i].size)
			(void)System_word(line, words[i].word, to, words[i].size);
		else
			*(int*)(void*)to = System_number(line, words[i].word, 0);
	}
	play->shuffle = System_number(line, "shuffle", 0) != 0;
	play->repeat = System_number(line, "repeat", 0) != 0;
	play->song = strcmp(what, "song") == 0 && play->place.path[0] && (play->place.kind == RESUME_FOLDER || play->place.kind == RESUME_PLAYLIST);
	play->station = strcmp(what, "station") == 0 && System_word(line, "url", play->url, sizeof(play->url));
	if (!play->song)
		play->place = (ResumePlace){0};
	return plays_here && System_number(line, "plays", 0) && (play->song || play->station);
}

static void add_number(char* line, size_t size, const char* word, int value) {
	char text[16];
	snprintf(text, sizeof(text), "%d", value);
	System_addWord(line, size, word, text);
}

bool Background_prepare(const BackgroundPlay* play) {
	char line[6000] = "keep";
	if (play->station) {
		add_number(line, sizeof(line), "kind", RESUME_FOLDER);
		System_addWord(line, sizeof(line), "url", play->url);
	}
	for (size_t i = 0; i < WORDS && !play->station; i++) {
		const char* from = (const char*)&play->place + words[i].at;
		if (words[i].size)
			System_addWord(line, sizeof(line), words[i].word, from);
		else
			add_number(line, sizeof(line), words[i].word, *(const int*)(const void*)from);
	}
	add_number(line, sizeof(line), "shuffle", play->shuffle);
	add_number(line, sizeof(line), "repeat", play->repeat);
	snprintf(prepared, sizeof(prepared), "%s", play->place.path);
	return System_tell(line, PREPARE_MS);
}

bool Background_goOn(const BackgroundPlay* play) {
	char line[64] = "keep go";
	if (play->song) {
		if (strcmp(prepared, play->place.path) != 0 && !Background_prepare(play))
			return false; /* the next one had begun meanwhile */
		add_number(line, sizeof(line), "position", play->place.position_ms);
	}
	if (!System_tell(line, TAKE_MS))
		return false;
	if (play->song) /* a station has nothing to do with where the last song was */
		Resume_giveAway();
	return true;
}
