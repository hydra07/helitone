#include "platform.h"

static void (*on_change)(int kind);
static unsigned seen;
static SystemState before;

/* Headphones in the jack are the same device as the speaker: it need not be opened anew for them. */
static OutputKind device_of(const SystemState* s) {
	return s->output == OUTPUT_HEADPHONES ? OUTPUT_SPEAKER : s->output;
}

static bool same_way(const SystemState* a, const SystemState* b) {
	return device_of(a) == device_of(b) && a->elsewhere == b->elsewhere && strcmp(a->route, b->route) == 0 && a->card == b->card && a->rate_count == b->rate_count && memcmp(a->rates, b->rates, sizeof(a->rates)) == 0;
}

void Output_open(void) {
	before = System_now();
	seen = System_version();
}

void Output_close(void) {
	on_change = NULL;
}

void Output_onChange(void (*changed)(int kind)) {
	on_change = changed;
}

OutputKind Output_kind(void) {
	return System_now().output;
}

bool Output_isTaken(void) {
	return System_now().is_taken;
}

bool Output_poll(void) {
	const unsigned version = System_version();
	if (version == seen)
		return false;
	seen = version;
	const SystemState now = System_now();
	const bool other = !same_way(&now, &before) || now.music != before.music;
	before = now;
	if (other && on_change)
		on_change(now.output);
	return other;
}

int Output_rateFor(int hz) {
	const SystemState now = System_now();
	int best = 0;
	for (int i = 0; i < now.rate_count; i++) {
		const int rate = now.rates[i];
		if (rate == hz)
			return hz;
		/* 44.1 kHz and its multiples go into each other without a rest, and so do those of 48 */
		const bool kin = rate % 11025 == 0 && hz % 11025 == 0 ? true : rate % 8000 == 0 && hz % 8000 == 0;
		const bool best_kin = best && (best % 11025 == 0 && hz % 11025 == 0 ? true : best % 8000 == 0 && hz % 8000 == 0);
		if (!best || (kin && !best_kin) || (kin == best_kin && abs(rate - hz) < abs(best - hz)))
			best = rate;
	}
	return best ? best : 48000;
}

int Volume_now(void) {
	return System_now().volume;
}

int Volume_music(void) {
	return System_now().music;
}

void Volume_apply(void) {
	System_volume();
}

void Volume_mute(void) {
	System_mute();
}
