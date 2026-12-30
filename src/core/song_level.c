#include "platform/platform.h"
#include "song_level.h"

#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "nxav/cue_sheet.h"
#include "nxav/media_tags.h"
#include "nxav/song_file.h"
#include "settings.h"

#define KEPT_FILE APP_DATA "/loudness.bin"
#define AIM_LUFS (-14.0f) /* as streaming services have it. ReplayGain aims at -18, which is little for a small speaker */
#define TAGS_AIM (-18.0f)
#define KEPT_MOST 40000 /* songs: 16 bytes each */
#define LOUDER_MOST 12.0f

typedef struct {
	uint64_t song;
	float lufs, peak;
} Heard;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Heard* heard;
static int heard_count, heard_room;
static bool was_read;

/* Its path and its size: another file under the same name is another song */
static uint64_t song_of(const char* path) {
	struct stat info;
	char room[1024];
	if (SongFile_isAddress(path) || stat(CueSheet_onCard(path, room, sizeof(room)), &info) != 0)
		return 0;
	uint64_t key = 14695981039346656037ull ^ (uint64_t)info.st_size;
	for (; *path; path++)
		key = (key ^ (unsigned char)*path) * 1099511628211ull;
	return key ? key : 1;
}

static bool add(Heard h) {
	if (heard_count >= KEPT_MOST)
		return false;
	if (heard_count == heard_room) {
		Heard* more = realloc(heard, sizeof(*heard) * (size_t)(heard_room + 256));
		if (!more)
			return false;
		heard = more;
		heard_room += 256;
	}
	heard[heard_count++] = h;
	return true;
}

static void read_kept(void) {
	was_read = true;
	FILE* file = fopen(KEPT_FILE, "rb");
	Heard h;
	while (file && fread(&h, sizeof(h), 1, file) == 1)
		if (h.song && isfinite(h.lufs) && h.lufs > -70.0f && h.lufs < 20.0f && isfinite(h.peak) && h.peak > 0.0f && !add(h))
			break;
	if (file)
		fclose(file);
}

static bool find(uint64_t song, Heard* found) {
	bool there = false;
	pthread_mutex_lock(&lock);
	if (!was_read)
		read_kept();
	for (int i = heard_count - 1; i >= 0 && !there; i--) /* the last one counts */
		if (heard[i].song == song) {
			*found = heard[i];
			there = true;
		}
	pthread_mutex_unlock(&lock);
	return there;
}

static void keep(Heard h) {
	pthread_mutex_lock(&lock);
	if (!was_read)
		read_kept();
	if (add(h)) {
		Folder_make(APP_DATA);
		FILE* file = fopen(KEPT_FILE, "ab");
		if (file) {
			(void)fwrite(&h, sizeof(h), 1, file);
			fclose(file);
		}
	}
	pthread_mutex_unlock(&lock);
}

void SongLevel_close(void) {
	pthread_mutex_lock(&lock);
	free(heard);
	heard = NULL;
	heard_count = heard_room = 0;
	was_read = false;
	pthread_mutex_unlock(&lock);
}

/* So many dB, but never so many that its loudest sample is cut off */
static float gain_of(float db, float peak) {
	const float gain = powf(10.0f, fminf(db, LOUDER_MOST) / 20.0f);
	return peak > 0.0f ? fminf(gain, 1.0f / peak) : fminf(gain, 1.0f);
}

void SongLevel_begin(AudioDecoderInfo* decoder, const char* path) {
	const int mode = Settings_get(SET_LEVEL);
	if (!mode || SongFile_isAddress(path))
		return;
	MediaTags tags;
	(void)MediaTags_read(path, MEDIA_TAGS_NAMES, &tags);
	const bool album = mode == LEVEL_ALBUM && !isnan(tags.album_gain);
	const float db = album ? tags.album_gain : tags.track_gain, peak = album && tags.album_peak > 0.0f ? tags.album_peak : tags.track_peak;
	MediaTags_free(&tags);
	if (!isnan(db)) {
		decoder->gain = gain_of(db + AIM_LUFS - TAGS_AIM, peak);
		Log_info("[Level] %+.1f dB, by its tag\n", (double)(20.0f * log10f(decoder->gain)));
		return;
	}
	Heard h;
	decoder->mark = song_of(path);
	if (find(decoder->mark, &h))
		decoder->gain = gain_of(AIM_LUFS - h.lufs, h.peak);
	else if (decoder->mark)
		stream_decoder_measure(decoder);
	if (decoder->gain != 1.0f)
		Log_info("[Level] %+.1f dB, as it was heard before\n", (double)(20.0f * log10f(decoder->gain)));
}

void SongLevel_learn(const AudioDecoderInfo* decoder) {
	Heard h = {.song = decoder->mark}, known;
	if (h.song && stream_decoder_loudness(decoder, &h.lufs, &h.peak) && h.lufs > -69.0f && h.peak > 0.0f && !find(h.song, &known)) {
		keep(h);
		Log_info("[Level] learned: %.1f LUFS, peak %.3f\n", (double)h.lufs, (double)h.peak);
	}
}
