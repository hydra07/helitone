#include "platform/platform.h"
#include "equalizer.h"

#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nxui/app/ui_language.h"

#define KEPT_FILE APP_DATA "/equalizer.cfg"
#define FILES_MOST 200
#define FILE_BYTES (64 * 1024)
#define NAME 96
#define WRITE_AFTER_MS 800
#define OWN "own"

const float Equalizer_hz[EQUALIZER_BANDS] = {31.25f, 62.5f, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};

/* What comes with the app. The first one is none. */
static const struct {
	const char* name;
	SoundShape shape;
} ready[] = {
	{N_("Off"), {.count = 0}},
	{N_("Bass"), {.bands = {{SOUND_BAND_LOW_SHELF, 110, 6, 0.7f}, {SOUND_BAND_PEAK, 300, -1.5f, 1}}, .count = 2}},
	{N_("Warm"), {.bands = {{SOUND_BAND_LOW_SHELF, 220, 3, 0.7f}, {SOUND_BAND_HIGH_SHELF, 6000, -2.5f, 0.7f}}, .count = 2}},
	{N_("Voices"), {.bands = {{SOUND_BAND_LOW_SHELF, 160, -3, 0.7f}, {SOUND_BAND_PEAK, 350, -1.5f, 1}, {SOUND_BAND_PEAK, 2800, 3.5f, 0.9f}}, .count = 3}},
	{N_("Bright"), {.bands = {{SOUND_BAND_HIGH_SHELF, 5000, 4.5f, 0.7f}}, .count = 1}},
	{N_("Quiet Listening"), {.bands = {{SOUND_BAND_LOW_SHELF, 95, 7, 0.7f}, {SOUND_BAND_HIGH_SHELF, 9000, 4, 0.7f}}, .count = 2}},
	{N_("Small Speaker"), {.bands = {{SOUND_BAND_HIGH_PASS, 140, 0, 0.7f}, {SOUND_BAND_PEAK, 260, 4, 0.9f}, {SOUND_BAND_PEAK, 3200, -2.5f, 1.2f}, {SOUND_BAND_HIGH_SHELF, 9000, 3, 0.7f}}, .count = 4}},
};
#define READY ((int)(sizeof(ready) / sizeof(ready[0])))

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
	char name[NAME]; /* of `ready` in English, OWN, or of a file without its ending */
	int own[EQUALIZER_BANDS];
	SoundShape shape; /* what that is */
} ways[EQUALIZER_WAYS];
static char (*files)[NAME];
static int file_count;
static unsigned stamp = 1;
static bool changed;
static uint32_t changed_at;

// ------------------------------------------------------------------ with the lock held

static int ready_named(const char* name) {
	for (int i = 0; i < READY; i++)
		if (strcmp(ready[i].name, name) == 0)
			return i;
	return -1;
}

static bool read_file(const char* name, SoundShape* shape) {
	char path[300];
	snprintf(path, sizeof(path), EQUALIZER_FOLDER "/%s.txt", name);
	char* text = File_read(path, FILE_BYTES);
	const bool fine = text && SoundShape_parse(text, shape);
	free(text);
	return fine;
}

static void work_out(int way) {
	SoundShape s;
	memset(&s, 0, sizeof(s));
	const int which = ready_named(ways[way].name);
	if (strcmp(ways[way].name, OWN) == 0) {
		s.count = EQUALIZER_BANDS;
		for (int i = 0; i < EQUALIZER_BANDS; i++)
			s.bands[i] = (SoundBand){SOUND_BAND_PEAK, Equalizer_hz[i], (float)ways[way].own[i], 1.2f};
		/* they overlap: what stands beside a loud one is made less, until the curve goes through all ten */
		for (int round = 0; round < 8; round++)
			for (int i = 0; i < EQUALIZER_BANDS; i++)
				s.bands[i].db = fmaxf(-24.0f, fminf(24.0f, s.bands[i].db + ((float)ways[way].own[i] - SoundShape_responseAt(&s, s.bands[i].hz, 48000)) * 0.6f));
		s.preamp_db = SoundShape_safePreamp(&s, 48000);
	} else if (which >= 0) {
		s = ready[which].shape;
		s.preamp_db = SoundShape_safePreamp(&s, 48000);
	} else if (!read_file(ways[way].name, &s)) { /* it is not there any more */
		snprintf(ways[way].name, NAME, "%s", ready[0].name);
	}
	ways[way].shape = s;
	stamp++;
}

static void note_change(void) {
	changed = true;
	changed_at = SDL_GetTicks();
}

static int by_name(const void* a, const void* b) {
	return strcasecmp(a, b);
}

static void list_files(void) {
	DIR* folder = opendir(EQUALIZER_FOLDER);
	free(files);
	files = NULL;
	file_count = 0;
	for (struct dirent* e; folder && file_count < FILES_MOST && (e = readdir(folder));) {
		const size_t n = strlen(e->d_name);
		if (e->d_name[0] == '.' || n < 5 || n - 4 >= NAME || strcasecmp(e->d_name + n - 4, ".txt") != 0)
			continue;
		if (file_count % 20 == 0) {
			char(*more)[NAME] = realloc(files, sizeof(*files) * (size_t)(file_count + 20));
			if (!more)
				break;
			files = more;
		}
		snprintf(files[file_count++], NAME, "%.*s", (int)(n - 4), e->d_name);
	}
	if (folder)
		closedir(folder);
	if (file_count)
		qsort(files, (size_t)file_count, sizeof(*files), by_name);
}

static void write_down(void) {
	static const char* const words[] = {"speaker", "wire", "headset"};
	Folder_make(APP_DATA);
	FILE* file = File_begin(KEPT_FILE);
	for (int w = 0; file && w < EQUALIZER_WAYS; w++) {
		fprintf(file, "%s=%s\n%s.own=", words[w], ways[w].name, words[w]);
		for (int i = 0; i < EQUALIZER_BANDS; i++)
			fprintf(file, "%s%d", i ? "," : "", ways[w].own[i]);
		fputc('\n', file);
	}
	(void)File_end(file, KEPT_FILE, true);
	changed = false;
}

// ------------------------------------------------------------------ for everybody

void Equalizer_open(void) {
	static const char* const words[] = {"speaker", "wire", "headset"};
	char* text = File_read(KEPT_FILE, FILE_BYTES);
	pthread_mutex_lock(&lock);
	for (int w = 0; w < EQUALIZER_WAYS; w++)
		snprintf(ways[w].name, NAME, "%s", ready[0].name);
	for (char *rest = text, *line; rest && (line = strsep(&rest, "\r\n"));) {
		char* value = strchr(line, '=');
		if (!value)
			continue;
		*value++ = '\0';
		for (int w = 0; w < EQUALIZER_WAYS; w++) {
			const size_t n = strlen(words[w]);
			if (strcmp(line, words[w]) == 0 && value[0] && !strchr(value, '/'))
				snprintf(ways[w].name, NAME, "%s", value);
			else if (strncmp(line, words[w], n) == 0 && strcmp(line + n, ".own") == 0)
				for (int i = 0; i < EQUALIZER_BANDS && *value; i++) {
					ways[w].own[i] = clamp((int)strtol(value, &value, 10), -EQUALIZER_MOST_DB, EQUALIZER_MOST_DB);
					value += *value == ',';
				}
		}
	}
	for (int w = 0; w < EQUALIZER_WAYS; w++)
		work_out(w);
	pthread_mutex_unlock(&lock);
	free(text);
}

void Equalizer_close(void) {
	pthread_mutex_lock(&lock);
	if (changed)
		write_down();
	free(files);
	files = NULL;
	file_count = 0;
	pthread_mutex_unlock(&lock);
}

void Equalizer_tick(void) {
	pthread_mutex_lock(&lock);
	if (changed && SDL_GetTicks() - changed_at >= WRITE_AFTER_MS)
		write_down();
	pthread_mutex_unlock(&lock);
}

EqualizerWay Equalizer_wayNow(void) {
	const OutputKind kind = Output_kind();
	return kind == OUTPUT_BLUETOOTH ? EQUALIZER_HEADSET : kind == OUTPUT_SPEAKER ? EQUALIZER_SPEAKER
																				 : EQUALIZER_WIRE;
}

void Equalizer_look(void) {
	pthread_mutex_lock(&lock);
	list_files();
	pthread_mutex_unlock(&lock);
}

void Equalizer_name(EqualizerWay way, char* name, size_t size) {
	pthread_mutex_lock(&lock);
	const int which = ready_named(ways[way].name);
	snprintf(name, size, "%s", which >= 0 ? T(ready[which].name) : strcmp(ways[way].name, OWN) == 0 ? T("My Own")
																									: ways[way].name);
	pthread_mutex_unlock(&lock);
}

/* In a row: those that are ready, the listener's own, and the files */
void Equalizer_step(EqualizerWay way, int by) {
	pthread_mutex_lock(&lock);
	const int all = READY + 1 + file_count;
	int at = ready_named(ways[way].name);
	if (at < 0)
		at = READY; /* also for a file that is not in the list */
	for (int i = 0; i < file_count; i++)
		if (strcmp(files[i], ways[way].name) == 0)
			at = READY + 1 + i;
	for (int tries = 0; tries < all; tries++) { /* a file with nothing in it is passed over */
		at = (at + by + all) % all;
		SoundShape unused;
		if (at <= READY || read_file(files[at - READY - 1], &unused))
			break;
	}
	snprintf(ways[way].name, NAME, "%s", at < READY ? ready[at].name : at == READY ? OWN
																				   : files[at - READY - 1]);
	work_out(way);
	note_change();
	pthread_mutex_unlock(&lock);
}

void Equalizer_shape(EqualizerWay way, SoundShape* shape) {
	pthread_mutex_lock(&lock);
	*shape = ways[way].shape;
	pthread_mutex_unlock(&lock);
}

unsigned Equalizer_stamp(void) {
	return __atomic_load_n(&stamp, __ATOMIC_ACQUIRE);
}

void Equalizer_turn(EqualizerWay way, int band, int by_db) {
	if (band < 0 || band >= EQUALIZER_BANDS)
		return;
	pthread_mutex_lock(&lock);
	if (strcmp(ways[way].name, OWN) != 0) {
		for (int i = 0; i < EQUALIZER_BANDS; i++)
			ways[way].own[i] = clamp((int)lroundf(SoundShape_responseAt(&ways[way].shape, Equalizer_hz[i], 48000)), -EQUALIZER_MOST_DB, EQUALIZER_MOST_DB);
		snprintf(ways[way].name, NAME, "%s", OWN);
	}
	ways[way].own[band] = clamp(ways[way].own[band] + by_db, -EQUALIZER_MOST_DB, EQUALIZER_MOST_DB);
	work_out(way);
	note_change();
	pthread_mutex_unlock(&lock);
}

void Equalizer_flatten(EqualizerWay way) {
	pthread_mutex_lock(&lock);
	memset(ways[way].own, 0, sizeof(ways[way].own));
	snprintf(ways[way].name, NAME, "%s", OWN);
	work_out(way);
	note_change();
	pthread_mutex_unlock(&lock);
}
