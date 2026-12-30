#include "cpu_governor.h"

#include <stddef.h>

/* A single frame this long was a synchronous load (directory scan, artwork
 * decode, network wait); jump straight to FULL instead of waiting for the
 * 3-of-8 window, since such work tends to come in bursts. */
#define NXCPU_SPIKE_WORK_MS (NXCPU_FRAME_WORK_MS * 4u)

static bool hold_active(const NxCpuGovernor* g, uint32_t now) {
	return g->hold_tier != NXCPU_TIER_NONE && (int32_t)(now - g->hold_until) < 0;
}

static NxCpuTier step_up(NxCpuTier tier) {
	return tier >= NXCPU_TIER_FULL ? NXCPU_TIER_FULL : (NxCpuTier)(tier + 1);
}

static void hold(NxCpuGovernor* g, uint32_t now, NxCpuTier tier, uint32_t ms) {
	uint32_t until = now + ms;
	if (hold_active(g, now)) {
		/* Holds only ever widen: a short frame hold must not cut an audio hold. */
		if (tier < g->hold_tier)
			tier = g->hold_tier;
		if ((int32_t)(until - g->hold_until) < 0)
			until = g->hold_until;
	}
	g->hold_tier = tier;
	g->hold_until = until;
}

static void note_input(NxCpuGovernor* g, uint32_t now, bool input) {
	if (input)
		g->input_at = now;
	g->rests = now - g->input_at >= NXCPU_IDLE_MS;
}

static NxCpuTier base_tier(const NxCpuGovernor* g) {
	if (g->dark)
		return NXCPU_TIER_IDLE;
	return g->rests ? NXCPU_TIER_IDLE : NXCPU_TIER_MENU;
}

static NxCpuTier effective(NxCpuGovernor* g, uint32_t now) {
	NxCpuTier tier = base_tier(g);
	if (hold_active(g, now)) {
		if (g->hold_tier > tier)
			tier = g->hold_tier;
	} else {
		g->hold_tier = NXCPU_TIER_NONE;
	}
	return tier;
}

static int popcount8(uint8_t bits) {
	int n = 0;
	for (; bits; bits &= (uint8_t)(bits - 1))
		n++;
	return n;
}

static void consume_starvation(NxCpuGovernor* g, uint32_t now, uint32_t starved,
							   bool playing) {
	uint32_t delta = starved - g->starve_seen;
	g->starve_seen = starved;
	if (!g->starve_primed) {
		g->starve_primed = true;
		return;
	}
	if (!playing || delta == 0)
		return;
	if (g->starve_count == 0 ||
		(uint32_t)(now - g->starve_window_start) >= NXCPU_STARVE_WINDOW_MS) {
		g->starve_window_start = now;
		g->starve_count = 0;
	}
	g->starve_count += delta;
	if (g->starve_count >= NXCPU_STARVE_EVENTS) {
		hold(g, now, step_up(effective(g, now)), NXCPU_STARVE_HOLD_MS);
		g->starve_count = 0;
	}
}

void NxCpuGovernor_init(NxCpuGovernor* g, uint32_t now, bool performance) {
	*g = (NxCpuGovernor){0};
	g->input_at = now;
	g->performance = performance;
	g->hold_tier = NXCPU_TIER_NONE;
	g->measured_tier = NXCPU_TIER_NONE;
}

void NxCpuGovernor_setPerformance(NxCpuGovernor* g, bool performance) {
	g->performance = performance;
	g->overrun_bits = 0;
	g->measured_tier = NXCPU_TIER_NONE;
}

NxCpuTier NxCpuGovernor_visibleFrame(NxCpuGovernor* g, uint32_t now, bool input,
									 uint32_t work_ms, uint32_t starved, bool playing) {
	g->dark = false;
	note_input(g, now, input);
	consume_starvation(g, now, starved, playing);
	if (g->performance)
		return NXCPU_TIER_FULL;

	NxCpuTier tier = effective(g, now);
	if (tier != g->measured_tier) {
		/* This frame's work ran under the previous cap: do not charge it. */
		g->overrun_bits = 0;
		g->measured_tier = tier;
		return tier;
	}
	if (tier == NXCPU_TIER_FULL)
		return tier;

	if (work_ms > NXCPU_SPIKE_WORK_MS) {
		hold(g, now, NXCPU_TIER_FULL, NXCPU_FRAME_HOLD_MS);
	} else {
		g->overrun_bits = (uint8_t)((g->overrun_bits << 1) |
									(work_ms > NXCPU_FRAME_WORK_MS ? 1u : 0u));
		if (popcount8(g->overrun_bits) < NXCPU_OVERRUN_FRAMES)
			return tier;
		hold(g, now, step_up(tier), NXCPU_FRAME_HOLD_MS);
	}
	g->overrun_bits = 0;
	tier = effective(g, now);
	g->measured_tier = tier;
	return tier;
}

NxCpuTier NxCpuGovernor_input(NxCpuGovernor* g, uint32_t now) {
	note_input(g, now, true);
	if (g->performance)
		return g->dark ? NXCPU_TIER_MENU : NXCPU_TIER_FULL;
	return effective(g, now);
}

NxCpuTier NxCpuGovernor_darkTick(NxCpuGovernor* g, uint32_t now, uint32_t starved,
								 bool playing) {
	consume_starvation(g, now, starved, playing);
	if (g->performance)
		return NXCPU_TIER_MENU;
	return effective(g, now);
}

NxCpuTier NxCpuGovernor_enterDark(NxCpuGovernor* g, uint32_t now) {
	g->dark = true;
	g->overrun_bits = 0;
	g->measured_tier = NXCPU_TIER_NONE;
	if (g->performance)
		return NXCPU_TIER_MENU;
	return effective(g, now);
}

NxCpuTier NxCpuGovernor_exitDark(NxCpuGovernor* g, uint32_t now) {
	g->dark = false;
	note_input(g, now, true);
	g->overrun_bits = 0;
	g->measured_tier = NXCPU_TIER_NONE;
	if (g->performance)
		return NXCPU_TIER_FULL;
	return effective(g, now);
}

void NxCpuGovernor_boost(NxCpuGovernor* g, uint32_t now, uint32_t ms) {
	hold(g, now, NXCPU_TIER_FULL, ms);
}

const char* NxCpuTier_name(NxCpuTier tier) {
	switch (tier) {
	case NXCPU_TIER_IDLE:
		return "idle";
	case NXCPU_TIER_MENU:
		return "menu";
	case NXCPU_TIER_FULL:
		return "full";
	default:
		return "none";
	}
}
