#include "sleep_timer.h"

#include <stdio.h>
#include "nxui/app/ui_language.h"

#define MINUTE_MS 60000u
#define FADE_MS 10000u
#define FADE_STEP_MS 100u
#define PAUSE_WAIT_MS 2000u /* the pause goes through the service's queue */

static const int choices[] = {0, 5, 10, 15, 20, 30, 45, 60, 75, 90, 120, 150, 180};
#define CHOICES (int)(sizeof(choices) / sizeof(choices[0]))

static int choice;
static uint32_t deadline;
static enum { WAITING,
			  FADING,
			  PAUSED,
			  OVER } phase;
static uint32_t stepped_at;

static int32_t left(uint32_t now) {
	return (int32_t)(deadline - now);
}

bool SleepTimer_isOn(void) {
	return choices[choice] != 0 || phase != WAITING;
}

uint32_t SleepTimer_rest(uint32_t now) {
	if (!SleepTimer_isOn())
		return UINT32_MAX;
	if (phase != WAITING || left(now) <= (int32_t)FADE_MS)
		return FADE_STEP_MS;
	return (uint32_t)left(now) - FADE_MS;
}

void SleepTimer_choose(int to, uint32_t now) {
	choice = to < 0 || to >= CHOICES ? 0 : to;
	deadline = now + (uint32_t)choices[choice] * MINUTE_MS;
	/* a fade that had begun is taken back by the next tick */
}

void SleepTimer_cycle(int dir, uint32_t now) {
	SleepTimer_choose((choice + (dir < 0 ? CHOICES - 1 : 1)) % CHOICES, now);
}

int SleepTimer_choices(void) {
	return CHOICES;
}

const char* SleepTimer_name(int which, char* out, size_t size) {
	if (choices[which] >= 60 && choices[which] % 60 == 0)
		snprintf(out, size, choices[which] == 60 ? T("1 hour") : T("%d hours"), choices[which] / 60);
	else if (choices[which] > 60)
		snprintf(out, size, T("%d h %d min"), choices[which] / 60, choices[which] % 60);
	else if (choices[which])
		snprintf(out, size, T("%d min"), choices[which]);
	else
		snprintf(out, size, "%s", T("Off"));
	return out;
}

int SleepTimer_length(int which) {
	return choices[which];
}

int SleepTimer_seconds(uint32_t now) {
	if (!choices[choice])
		return 0;
	const int seconds = (int)((left(now) + 999) / 1000);
	return seconds < 1 ? 1 : seconds;
}

const char* SleepTimer_label(uint32_t now) {
	static char text[24];
	if (!choices[choice])
		return N_("Off");
	const int minutes = (SleepTimer_seconds(now) + 59) / 60;
	snprintf(text, sizeof(text), minutes == choices[choice] ? T("%d min") : T("%d min left"), minutes);
	return text;
}

SleepTimerStep SleepTimer_tick(uint32_t now, bool playing, float* volume) {
	const bool on = choices[choice] != 0;
	if (phase == PAUSED) {
		if (playing && now - stepped_at < PAUSE_WAIT_MS)
			return SLEEP_TIMER_NOTHING;
		phase = playing ? WAITING : OVER;
		*volume = 1.0f; /* for the next time something plays */
		return SLEEP_TIMER_VOLUME;
	}
	if (phase == OVER) {
		phase = WAITING;
		return playing ? SLEEP_TIMER_NOTHING : SLEEP_TIMER_SLEEP;
	}
	if (phase == FADING && (!on || !playing || left(now) > (int32_t)FADE_MS)) {
		/* changed, or stopped by hand */
		phase = WAITING;
		if (on && !playing)
			choice = 0;
		*volume = 1.0f;
		return SLEEP_TIMER_VOLUME;
	}
	if (!on || left(now) > (int32_t)FADE_MS)
		return SLEEP_TIMER_NOTHING;
	if (!playing) {
		if (left(now) <= 0)
			choice = 0;
		return SLEEP_TIMER_NOTHING;
	}
	if (left(now) <= 0) {
		choice = 0;
		phase = PAUSED;
		stepped_at = now;
		return SLEEP_TIMER_PAUSE;
	}
	if (phase == FADING && now - stepped_at < FADE_STEP_MS)
		return SLEEP_TIMER_NOTHING;
	phase = FADING;
	stepped_at = now;
	*volume = (float)left(now) / (float)FADE_MS;
	return SLEEP_TIMER_VOLUME;
}

bool SleepTimer_tell(int64_t ms, int64_t deep_ms, char* out, size_t size) {
	const bool deep = deep_ms >= 60 * 1000;
	const int minutes = (int)((deep ? deep_ms : ms) / 60000);
	if (minutes < (deep ? 1 : 10))
		return false;
	if (minutes >= 60)
		snprintf(out, size, deep ? T("Slept deeply for %d h %d min") : T("Slept lightly for %d h %d min"), minutes / 60, minutes % 60);
	else
		snprintf(out, size, deep ? T("Slept deeply for %d min") : T("Slept lightly for %d min"), minutes);
	return true;
}
