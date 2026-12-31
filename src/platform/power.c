#include "platform.h"

#define HOLD_MS 1000		/* the power button, and it is switched off */
#define AFTER_SLEEP_MS 1000 /* the press that woke it may still come */

static struct {
	uint32_t touched_at, pressed_at, awake_at;
	bool allowed, begun;
} power = {.allowed = true};

static uint32_t some(uint32_t ticks) {
	return ticks ? ticks : 1;
}

void Power_allowSleep(bool on) {
	power.allowed = on;
}

bool Power_staysAwake(void) {
	const SystemState now = System_now();
	return !power.allowed || now.elsewhere || now.stay_awake;
}

void Power_restart(void) {
	power.touched_at = SDL_GetTicks();
}

void Power_light(bool on) {
	System_light(on);
}

void Power_sleep(void) {
	Screen_clear();
	Gpu_clear();
	Screen_show(screen);
	if (!System_sleep()) /* it could not, and is being switched off */
		exit(0);
	Keys_poll();
	Keys_forget();
	power.awake_at = some(SDL_GetTicks());
	power.pressed_at = 0;
	Power_restart();
}

void Power_off(void) {
	Splash_show(NULL);
	System_off();
	exit(0);
}

bool Power_tick(bool* dirty, void (*before)(void), void (*after)(void)) {
	const uint32_t now = SDL_GetTicks();
	bool sleeps = false;
	if (!power.begun) {
		power.begun = true;
		power.touched_at = now; /* and not what the clock says by now: it would be after `now`, and so an eternity ago */
	}
	if (Keys_anyDown())
		power.touched_at = now;
	if (Keys_wentDown(KEYS_POWER) && !(power.awake_at && now - power.awake_at < AFTER_SLEEP_MS))
		power.pressed_at = some(now);
	if (power.pressed_at && Keys_isDown(KEYS_POWER) && now - power.pressed_at >= HOLD_MS)
		Power_off();
	if (power.pressed_at && Keys_wentUp(KEYS_POWER)) {
		power.pressed_at = 0;
		sleeps = !System_now().elsewhere;
	}
	const uint32_t after_ms = (uint32_t)Look_dimSeconds() * 1000;
	if (!sleeps && after_ms && now - power.touched_at >= after_ms)
		sleeps = !Power_staysAwake();
	if (!sleeps)
		return false;
	if (before)
		before();
	Power_sleep();
	if (after)
		after();
	*dirty = true;
	return true;
}
