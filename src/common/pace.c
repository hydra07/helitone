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

#define START_MS 2000 /* the first page, with all its pictures */
#define QUIET_AFTER_MS 30000
#define QUIET_FRAME_MS 34 /* a little over two of the panel's: each pass falls on every second one */

static NxCpuGovernor governor;
static NxCpuTier is = NXCPU_TIER_NONE;
static uint32_t frame_began, fast_until;

static void go(NxCpuTier tier) {
	static const UIClock clocks[] = {[NXCPU_TIER_IDLE] = UI_CLOCK_REST, [NXCPU_TIER_MENU] = UI_CLOCK_PAGE, [NXCPU_TIER_FULL] = UI_CLOCK_MOST};
	if (tier != is && tier != NXCPU_TIER_NONE)
		UIClock_set(clocks[is = tier]);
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
	frame_began = now;
	(void)stumbles(&plays);
}

void Pace_finish(void) {
	UIClock_handBack();
}

void Pace_button(void) {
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
	go(on ? NxCpuGovernor_enterDark(&governor, now) : NxCpuGovernor_exitDark(&governor, now));
	frame_began = now;
}

void Pace_stayFast(uint32_t ms) {
	fast_until = SDL_GetTicks() + ms;
}

bool Pace_isQuiet(void) {
	if (Settings_get(SET_FAST) || Dark_untouchedMs() < QUIET_AFTER_MS)
		return false;
	return (int32_t)(fast_until - SDL_GetTicks()) <= 0 && !UIMotion_needsRender() && !UISprites_moving();
}

void Pace_frame(void) {
	bool plays;
	const uint32_t late = stumbles(&plays), now = SDL_GetTicks(), work = now - frame_began;
	go(NxCpuGovernor_visibleFrame(&governor, now, Keys_anyDown(), work, late, plays));
	if (!Pace_isQuiet())
		Screen_rest();
	else if (work < QUIET_FRAME_MS)
		SDL_Delay(QUIET_FRAME_MS - work);
	frame_began = SDL_GetTicks();
}

void Pace_darkPass(void) {
	bool plays;
	const uint32_t late = stumbles(&plays);
	go(NxCpuGovernor_darkTick(&governor, SDL_GetTicks(), late, plays));
}
