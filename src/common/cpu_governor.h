#ifndef CPU_GOVERNOR_H
#define CPU_GOVERNOR_H

#include <stdbool.h>
#include <stdint.h>

/* How fast the processor may run for what is seen and heard. A pure state machine (no sysfs, no SDL), so that the
 * tests can drive it with a clock of their own:
 *
 *   tier       nxui/app/ui_clock.h   on tg5040
 *   IDLE       UI_CLOCK_REST         408-600 MHz, a page at rest
 *   MENU       UI_CLOCK_PAGE         held at 1008 MHz
 *   FULL       UI_CLOCK_MOST         1008-2000 MHz
 *
 * A visible page has MENU while somebody presses buttons, and IDLE after
 * NXCPU_IDLE_MS without one. Two guards step a tier up and
 * hold it, so the low caps can never cost audio or responsiveness:
 *   - frame budget: NXCPU_OVERRUN_FRAMES of the last 8 visible frames spent
 *     more than NXCPU_FRAME_WORK_MS of work before Screen_rest;
 *   - audio starvation: the SDL callback came up short while PLAYING.
 * The screen-off (audio-only) loop starts from IDLE and uses only the audio
 * guard. Performance mode restores the previous fixed behaviour (FULL while
 * visible, MENU while dark). */

typedef enum {
	NXCPU_TIER_NONE = -1,
	NXCPU_TIER_IDLE = 0,
	NXCPU_TIER_MENU = 1,
	NXCPU_TIER_FULL = 2,
} NxCpuTier;

#define NXCPU_IDLE_MS 3000u
#define NXCPU_FRAME_WORK_MS 14u		/* of the 16.7 ms slot; the wait for the display does not count */
#define NXCPU_OVERRUN_FRAMES 3		/* of the last 8 */
#define NXCPU_FRAME_HOLD_MS 5000u	/* re-probe the lower tier after this */
#define NXCPU_STARVE_HOLD_MS 30000u /* audio is never re-risked quickly */
#define NXCPU_STARVE_EVENTS 2u		/* short callbacks within the window */
#define NXCPU_STARVE_WINDOW_MS 2000u

typedef struct {
	uint32_t input_at;
	bool rests; /* no button for NXCPU_IDLE_MS */
	bool performance;
	bool dark;
	NxCpuTier hold_tier;
	uint32_t hold_until;
	uint8_t overrun_bits;
	NxCpuTier measured_tier; /* tier the overrun window was measured under */
	uint32_t starve_seen;	 /* last cumulative counter value consumed */
	uint32_t starve_window_start;
	uint32_t starve_count;
	bool starve_primed;
} NxCpuGovernor;

void NxCpuGovernor_init(NxCpuGovernor* g, uint32_t now, bool performance);
void NxCpuGovernor_setPerformance(NxCpuGovernor* g, bool performance);

/* One visible frame, called right before Screen_rest. `input`: any button held in
 * this poll. `work_ms`: time since the previous sync returned. `starved`: the
 * engine's cumulative short-callback counter; `playing`: playback is in the
 * PLAYING state (underruns while loading/buffering are expected). */
NxCpuTier NxCpuGovernor_visibleFrame(NxCpuGovernor* g, uint32_t now, bool input,
									 uint32_t work_ms, uint32_t starved, bool playing);

/* Input edge, called as soon as the poll that saw it: leaves IDLE before the
 * frame that reacts to the button renders (a sysfs max write is immediate). */
NxCpuTier NxCpuGovernor_input(NxCpuGovernor* g, uint32_t now);

/* One screen-off wait slice. */
NxCpuTier NxCpuGovernor_darkTick(NxCpuGovernor* g, uint32_t now, uint32_t starved,
								 bool playing);

/* Screen-off entry/exit. Exit counts as input: the wake gesture is one. */
NxCpuTier NxCpuGovernor_enterDark(NxCpuGovernor* g, uint32_t now);
NxCpuTier NxCpuGovernor_exitDark(NxCpuGovernor* g, uint32_t now);

/* Known-heavy foreground work (library scan, artwork decode): FULL for `ms`. */
void NxCpuGovernor_boost(NxCpuGovernor* g, uint32_t now, uint32_t ms);

const char* NxCpuTier_name(NxCpuTier tier);

#endif
