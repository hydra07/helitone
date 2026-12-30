#ifndef SLEEP_TIMER_H
#define SLEEP_TIMER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Stops the music after a chosen time: it fades over the last seconds, is paused,
 * and the device goes to sleep at once. For one evening only, so nothing is saved.
 * UI thread.
 */
typedef enum {
	SLEEP_TIMER_NOTHING = 0,
	SLEEP_TIMER_VOLUME, /* set the volume to *volume */
	SLEEP_TIMER_PAUSE,	/* pause what plays */
	SLEEP_TIMER_SLEEP	/* it is paused: the device can sleep now */
} SleepTimerStep;

/* The next (dir > 0) or previous choice: Off, or 5 minutes to 3 hours from now. */
void SleepTimer_cycle(int dir, uint32_t now);
/* The same by its place in the list, 0 is Off; how many there are, their minutes, and what each says. */
void SleepTimer_choose(int choice, uint32_t now);
int SleepTimer_choices(void);
int SleepTimer_length(int choice);
const char* SleepTimer_name(int choice, char* out, size_t size);
bool SleepTimer_isOn(void);
/* Left, 0 when it is off. */
int SleepTimer_seconds(uint32_t now);
/* How long the next tick may be away. */
uint32_t SleepTimer_rest(uint32_t now);
/* "Off", or the minutes left. Valid until the next call. */
const char* SleepTimer_label(uint32_t now);
/* Call from every loop; `playing` is only read while the timer is on. */
SleepTimerStep SleepTimer_tick(uint32_t now, bool playing, float* volume);

/* What a sleep was, once the device is awake again: `deep_ms` of the `ms` its processor stood still, the rest
 * of them only the screen was off. False: too short to speak of. */
bool SleepTimer_tell(int64_t ms, int64_t deep_ms, char* out, size_t size);

#endif
