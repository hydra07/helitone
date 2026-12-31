#include "settings.h"

#include <unistd.h>

#include "platform/platform.h"
#include "nxav/song_join.h"
#include "nxui/app/ui_language.h"

#define FILE_OF_THEM APP_DATA "/settings.cfg"
#define WRITE_AFTER_MS 500
#define VALUES 6

/* The first word is its line in the file. The value it has at first is the one with this place. */
static const struct {
	const char* word;
	int first, count;
	int values[VALUES];
	const char* labels[VALUES];
} table[SETTINGS] = {
	[SET_SCREEN_OFF] = {"screen_off_timeout", 2, 6, {15, 30, 60, 90, 120, 0}, {"15s", "30s", "60s", "90s", "120s", N_("Off")}},
	[SET_WORDS] = {"lyrics_view", 0, 2, {0, 1}, {N_("Off"), N_("On")}},
	[SET_WORDS_LOOK] = {"lyrics_look", 0, 2, {0, 1}, {N_("Lyrics line by line"), N_("Lyrics around the record")}},
	[SET_BASS_FILTER] = {"bass_filter_hz", 3, 6, {0, 80, 100, 120, 150, 200}, {N_("Off"), "80 Hz", "100 Hz", "120 Hz", "150 Hz", "200 Hz"}},
	[SET_LIMITER] = {"soft_limiter", 2, 4, {0, 1, 2, 3}, {N_("Off"), N_("Mild"), N_("Medium"), N_("Strong")}},
	[SET_SOURCE_RATE] = {"sample_rate_follow", 1, 2, {0, 1}, {N_("Device default"), N_("Follow source")}},
	[SET_RESAMPLER] = {"resampler_quality", 0, 3, {0, 1, 2}, {N_("Fast"), N_("Medium"), N_("Best")}},
	[SET_JOIN] = {"song_join", 0, 3, {JOIN_NONE, JOIN_FADE, JOIN_BEAT}, {N_("No gap"), N_("Crossfade"), N_("Beat match")}},
	[SET_LEVEL] = {"song_level", 0, 3, {LEVEL_OFF, LEVEL_SONG, LEVEL_ALBUM}, {N_("Off"), N_("By Song"), N_("By Album")}},
	[SET_EARS] = {"headphone_image", 0, 3, {EARS_WIDE, EARS_NATURAL, EARS_MONO}, {N_("Stereo"), N_("Natural"), N_("Mono")}},
	[SET_BUFFER] = {"buffer_frames", 1, 3, {1024, 2048, 4096}, {"1024", "2048", "4096"}},
	[SET_EFFECTS] = {"effects_quality", 1, 4, {0, 1, 2, 3}, {N_("Off"), N_("Low"), N_("Balanced"), N_("High")}},
	[SET_STILL] = {"reduced_motion", 0, 2, {0, 1}, {N_("Off"), N_("On")}},
	[SET_LIGHT] = {"light_appearance", 0, 2, {0, 1}, {N_("Dark"), N_("Light")}},
	[SET_FAST] = {"performance_mode", 0, 2, {0, 1}, {N_("Balanced"), N_("Performance")}},
	[SET_PORT_DAC] = {"usb_port_dac", 0, 2, {0, 1}, {N_("Charging"), "DAC"}},
	[SET_KEEP_PLAYING] = {"keep_playing", 0, 2, {0, 1}, {N_("Off"), N_("On")}},
	[SET_PHONE] = {"phone", 0, 2, {0, 1}, {N_("Off"), N_("On")}},
	[SET_WIFI_RESTS] = {"wifi_rests", 0, 2, {0, 1}, {N_("Off"), N_("On")}},
};

static int places[SETTINGS]; /* which one of its values each has */
static bool changed;
static uint32_t changed_at;

static int place_of(Setting which, int value) {
	for (int i = 0; i < table[which].count; i++)
		if (table[which].values[i] == value)
			return i;
	return -1;
}

void Settings_open(void) {
	char line[128];
	for (int i = 0; i < SETTINGS; i++)
		places[i] = table[i].first;
	FILE* file = fopen(FILE_OF_THEM, "r");
	while (file && fgets(line, sizeof(line), file)) {
		char* value = strchr(line, '=');
		if (value)
			*value++ = '\0';
		for (int i = 0; value && i < SETTINGS; i++) {
			const int place = strcmp(line, table[i].word) == 0 ? place_of((Setting)i, atoi(value)) : -1;
			places[i] = place < 0 ? places[i] : place;
		}
	}
	if (file)
		fclose(file);
}

static void write_down(void) {
	Folder_make(APP_DATA);
	FILE* file = File_begin(FILE_OF_THEM);
	for (int i = 0; file && i < SETTINGS; i++)
		fprintf(file, "%s=%d\n", table[i].word, table[i].values[places[i]]);
	(void)File_end(file, FILE_OF_THEM, true);
	changed = false;
}

void Settings_tick(void) {
	if (changed && SDL_GetTicks() - changed_at >= WRITE_AFTER_MS)
		write_down();
}

void Settings_close(void) {
	if (changed)
		write_down();
}

static int place_now(Setting which) {
	return __atomic_load_n(&places[which], __ATOMIC_RELAXED);
}

static void put(Setting which, int place) {
	if (place < 0 || place == place_now(which))
		return;
	__atomic_store_n(&places[which], place, __ATOMIC_RELAXED);
	changed = true;
	changed_at = SDL_GetTicks();
}

int Settings_get(Setting which) {
	return table[which].values[place_now(which)];
}

void Settings_set(Setting which, int value) {
	put(which, place_of(which, value));
}

void Settings_step(Setting which, int by) {
	put(which, (place_now(which) + by + table[which].count) % table[which].count);
}

const char* Settings_label(Setting which) {
	return table[which].labels[place_now(which)];
}

float Settings_limiterThreshold(void) {
	static const float thresholds[] = {0, 0.7f, 0.6f, 0.5f};
	return thresholds[Settings_get(SET_LIMITER)];
}
