#include "awake.h"

#include <pthread.h>
#include <time.h>

#include "over_page.h"
#include "platform/platform.h"
#include "playing.h"
#include "sleep_timer.h"
#include "nxnet/wifi_power.h"
#include "nxui/app/ui_effects.h"
#include "nxui/app/ui_panel.h"
#include "nxui/app/ui_shell.h"

#define HOLD_MS 1000		/* held so long, the device is switched off */
#define AFTER_SLEEP_MS 1000 /* the press that woke it may only be told of now */
#define TAP_MS 1000			/* a page that did not turn the screen off by then had something better to do */
#define SAY_MS 600
#define LID_MS 250 /* so often it is looked at */

static struct {
	uint32_t pressed, tapped; /* when; 0: not */
	bool woke_with_it;		  /* that press has done what it was for */
} power;
static uint32_t slept_at;	  /* 0: never */
static uint32_t silent_since; /* in the dark; 0: something plays */
static bool slept_dark;		  /* it did, and the page does not know yet */
static bool soon;
static bool idle_is_old; /* nobody has counted for a while how long the device was not touched */

static uint32_t now_not_0(void) {
	return SDL_GetTicks() | 1;
}

// ------------------------------------------------------------------ who holds it

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool for_playing, held;
static int jobs;

static void apply(void) {
	const bool now = for_playing || jobs > 0;
	if (now != held)
		Power_allowSleep(!now);
	held = now;
}

void Awake_forPlaying(bool on) {
	if (!on && for_playing) /* only this thread writes it */
		on = Playing_isOn();
	pthread_mutex_lock(&lock);
	for_playing = on;
	apply();
	pthread_mutex_unlock(&lock);
}

void Awake_hold(bool on) {
	pthread_mutex_lock(&lock);
	jobs += on ? 1 : -1;
	apply();
	pthread_mutex_unlock(&lock);
}

void Awake_letGo(void) {
	pthread_mutex_lock(&lock);
	for_playing = false;
	jobs = 0;
	apply();
	pthread_mutex_unlock(&lock);
}

// ------------------------------------------------------------------ a sleep

/* From outside every sleep is the same dark screen. So it is said before, and after it what it was: one clock goes on
 * while the processor stands still, the other does not. */
static struct {
	int64_t all, awake;
} began;
static char note[96];

static int64_t clock_ms(clockid_t which) {
	struct timespec t;
	clock_gettime(which, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void note_begin(void) {
	began.all = clock_ms(CLOCK_BOOTTIME);
	began.awake = clock_ms(CLOCK_MONOTONIC);
}

static void note_end(void) {
	const int64_t all = clock_ms(CLOCK_BOOTTIME) - began.all, awake = clock_ms(CLOCK_MONOTONIC) - began.awake;
	if (!SleepTimer_tell(all, all - awake, note, sizeof(note)))
		note[0] = '\0';
	slept_at = now_not_0();
}

const char* Awake_note(char* out, size_t size) {
	if (!note[0])
		return NULL;
	snprintf(out, size, "%s", note);
	note[0] = '\0';
	return out;
}

static SDL_Surface* seen;

static void before(void) {
	if (seen && !Keys_isDown(KEYS_POWER)) { /* held, it goes off and not to sleep */
		Over_goesToSleep(seen);
		UIApp_presentFrame(seen);
		SDL_Delay(SAY_MS);
	}
	note_begin();
}

static void after(void) {
	note_end();
}

// ------------------------------------------------------------------ on a page that is seen

/* True: the button is ours, from the press to the release. */
static bool take_power(void) {
	const uint32_t now = now_not_0();
	if (!power.pressed) {
		const bool just_woke = slept_at && now - slept_at < AFTER_SLEEP_MS;
		if (!Keys_wentDown(KEYS_POWER) || just_woke || Screen_isElsewhere() || !Playing_isOn())
			return false;
		power.pressed = now;
		power.woke_with_it = false;
	} else if (!Keys_isDown(KEYS_POWER)) {
		power.pressed = 0;
		if (!power.woke_with_it)
			power.tapped = now;
	} else if (now - power.pressed >= HOLD_MS) {
		power.pressed = 0;
		Power_off();
	}
	return true;
}

/* Of a device that folds: 1 when it was just opened, -1 when it was closed. */
static int lid_moved(void) {
	static bool open = true;
	static uint32_t looked;
	const uint32_t now = SDL_GetTicks();
	if (now - looked < LID_MS)
		return 0;
	looked = now;
	const bool was = open;
	open = System_now().lid_open;
	return open - was;
}

void Awake_soon(void) {
	soon = true;
}

void Awake_tick(SDL_Surface* screen, bool* dirty) {
	seen = screen;
	if (lid_moved() < 0) { /* as a tap on the power button: the music goes on, else it sleeps */
		if (Playing_isOn())
			power.tapped = now_not_0();
		else
			soon = true;
	}
	if (take_power())
		return;
	if (soon) {
		soon = false;
		if (Screen_isElsewhere() || Playing_isOn())
			return;
		before();
		Power_sleep();
		after();
		idle_is_old = *dirty = true;
		UIEffects_touchScreen();
		return;
	}
	if (idle_is_old) /* it would count from before the dark, and sleep at once */
		Power_restart();
	idle_is_old = false;
	if (Power_tick(dirty, before, after))
		UIEffects_touchScreen();
}

bool Awake_powerTapped(void) {
	return power.tapped != 0;
}

bool Awake_takeTap(void) {
	const uint32_t tapped = power.tapped;
	power.tapped = 0;
	return tapped && SDL_GetTicks() - tapped + 1 < TAP_MS;
}

// ------------------------------------------------------------------ in the dark

/* Nobody else counts there. Music that had ended kept the device awake until the battery was empty. */
void Awake_tickDark(void) {
	const uint32_t now = now_not_0(), most = Look_dimSeconds() * 1000;
	if (Playing_isOn()) {
		silent_since = 0;
		return;
	}
	if (!silent_since) {
		silent_since = now;
		Awake_forPlaying(false);
	}
	if (!soon && (!most || now - silent_since < most))
		return;
	soon = false;
	if (Power_staysAwake())
		return;
	silent_since = 0;
	WifiPower_rest();
	note_begin();
	Power_sleep();
	note_end();
	slept_dark = true;
}

bool Awake_wakes(void) {
	if (lid_moved() > 0)
		return true;
	if (!Keys_wentDown(KEYS_POWER))
		return slept_dark;
	power.pressed = now_not_0();
	power.woke_with_it = true;
	return true;
}

void Awake_lightAgain(void) {
	slept_dark = false;
	silent_since = 0;
	idle_is_old = true;
}
