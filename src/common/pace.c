#include "pace.h"

#include <SDL2/SDL.h>

#include "cpu_governor.h"
#include "dark.h"
#include "platform/platform.h"
#include "player.h"
#include "playing.h"
#include "settings.h"
#include "nxui/app/ui_clock.h"
#include "nxui/app/ui_motion.h"
#include "nxui/app/ui_sprites.h"
#include "nxui/app/ui_wait.h"

#define START_MS 2000 /* the first page, with all its pictures */
#define PRESSED_MS 80 /* a button changes the page: that is half a frame's work or more, all at once */
#define PRESSED_MHZ 1600
#define STILL_PASSES 10		/* so many without a frame: nothing moves on this page */
#define STILL_MS 80			/* then it is looked at so often, and at once when a button is touched */
#define QUIET_AFTER_MS 2000 /* then what still moves does so by itself, and for long: bars, words that are sung */

static NxCpuGovernor governor;
static NxCpuTier is = NXCPU_TIER_NONE;
static uint32_t fast_until, pressed_until; /* pressed_until 0: not now */

static void go(NxCpuTier tier) {
	static const UIClock clocks[] = {[NXCPU_TIER_IDLE] = UI_CLOCK_REST, [NXCPU_TIER_MENU] = UI_CLOCK_PAGE, [NXCPU_TIER_FULL] = UI_CLOCK_MOST};
	if (tier == NXCPU_TIER_NONE || (tier == is && !pressed_until))
		return;
	is = tier;
	if (pressed_until && (int32_t)(pressed_until - SDL_GetTicks()) > 0)
		return; /* it is told then */
	pressed_until = 0;
	UIClock_set(clocks[tier]);
}

/* The kernel's own choice comes some frames after the work. Done sooner the processor also rests sooner. */
static void hurry(void) {
	if (Dark_is() || !Keys_repeats(~0))
		return;
	pressed_until = (SDL_GetTicks() + PRESSED_MS) | 1;
	UIClock_hold(PRESSED_MHZ);
}

/* How often the sound came too late, and whether that is of any interest: only a song that plays can stumble. */
static uint32_t stumbles(bool* plays) {
	static uint32_t known;
	const uint32_t count = Player_audioStarvedCallbacks();
	PlaybackSnapshot s;
	*plays = count != known && Playing_read(&s) && s.state == PLAYBACK_STATE_PLAYING;
	return known = count;
}

void Pace_start(void) {
	bool plays;
	const uint32_t now = SDL_GetTicks();
	NxCpuGovernor_init(&governor, now, Settings_get(SET_FAST));
	is = NXCPU_TIER_FULL; /* main() has begun like that */
	Pace_boost(START_MS);
	Screen_restOf(0); /* the first pass begins here */
	(void)stumbles(&plays);
}

void Pace_finish(void) {
	pressed_until = 0;
	UIClock_handBack();
}

void Pace_button(void) {
	hurry();
	go(NxCpuGovernor_input(&governor, SDL_GetTicks()));
}

void Pace_setMost(bool on) {
	NxCpuGovernor_setPerformance(&governor, on);
	if (Dark_is())
		Pace_darkPass();
	else
		Pace_button();
}

void Pace_boost(uint32_t ms) {
	NxCpuGovernor_boost(&governor, SDL_GetTicks(), ms);
	if (!Dark_is())
		Pace_button();
}

void Pace_dark(bool on) {
	const uint32_t now = SDL_GetTicks();
	if (pressed_until)
		is = NXCPU_TIER_NONE; /* whatever it is now, it is to be told */
	pressed_until = 0;
	go(on ? NxCpuGovernor_enterDark(&governor, now) : NxCpuGovernor_exitDark(&governor, now));
	Screen_restOf(0);
}

void Pace_stayFast(uint32_t ms) {
	fast_until = SDL_GetTicks() + ms;
}

bool Pace_isQuiet(void) {
	if (Settings_get(SET_FAST) || Dark_untouchedMs() < QUIET_AFTER_MS)
		return false;
	return (int32_t)(fast_until - SDL_GetTicks()) <= 0 && !UIMotion_needsRender() && !UISprites_moving();
}

/* A page at rest: whatever changes by itself (the time, a cover that has come) may do so a moment later. */
static bool is_still(void) {
	return Screen_stillPasses() >= STILL_PASSES && !Keys_anyDown() && (int32_t)(fast_until - SDL_GetTicks()) <= 0 && !UIMotion_needsRender() &&
		   !UISprites_moving() && UIWait_sees();
}

void Pace_frame(void) {
	bool plays;
	const uint32_t late = stumbles(&plays);
	go(NxCpuGovernor_visibleFrame(&governor, SDL_GetTicks(), Keys_anyDown(), (uint32_t)Screen_workMs(), late, plays));
	if (is_still()) {
		(void)UIWait_forButton(STILL_MS);
		Screen_restOf(0);
	} else if (Pace_isQuiet())
		Screen_restEven();
	else
		Screen_rest();
}

void Pace_darkPass(void) {
	bool plays;
	const uint32_t late = stumbles(&plays);
	go(NxCpuGovernor_darkTick(&governor, SDL_GetTicks(), late, plays));
}
