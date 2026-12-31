#include "spectrum_curves.h"

#include <math.h>

#include "platform/platform.h"

#define AHEAD 0.32f /* the light of what is still to come */
#define VEILS 3
static const float veil_reach[VEILS] = {1.0f, 0.78f, 0.58f}, veil_side[VEILS] = {0.0f, 0.045f, -0.05f};

/* ------------------------------------------------------------- the curves themselves */

/* Leaves the ground at the ends and meets it there again */
static float tied(float t, float steep) {
	const float edge = fminf(1.0f, fminf(t, 1.0f - t) * steep);
	return edge * (2.0f - edge);
}

/* The bars as a smooth line, at `t` of 0..1. */
static float height_at(const Curves* c, float t) {
	const float at = t * (float)(c->bar_count - 1);
	const int i = (int)at < c->bar_count - 2 ? (int)at : c->bar_count - 2;
	const float k = at - (float)i;
	const float p1 = c->bars[i].level, p2 = c->bars[i + 1].level;
	const float p0 = i > 0 ? c->bars[i - 1].level : p1, p3 = i + 2 < c->bar_count ? c->bars[i + 2].level : p2;
	const float v = 0.5f * (2.0f * p1 + (p2 - p0) * k + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * k * k + (3.0f * p1 - p0 - 3.0f * p2 + p3) * k * k * k);
	return fmaxf(0.0f, fminf(1.0f, v)) * tied(t, 12.0f);
}

static float veil_at(const Curves* c, int k, float t) {
	const float drift = veil_side[k] + 0.018f * sinf(c->seconds * (0.7f + 0.23f * (float)k) + (float)k * 2.1f);
	return veil_reach[k] * height_at(c, fmaxf(0.0f, fminf(1.0f, t + drift * sinf((float)M_PI * t))));
}

static float trace_at(const Curves* c, int i) {
	return c->trace[i] * tied((float)i / (float)(SOUND_EAR_POINTS - 1), 10.0f);
}

static SpectrumColour colour_of(const Curves* c, float t, bool heard) {
	return heard ? c->colour_at(fminf(1.0f, t)) : (SpectrumColour){255, 255, 255};
}

/* How a line and the light under it look, heard or not */
typedef struct {
	float half, light, under, glow; /* half its width; the light of all of it, below it and around it */
} Look;
static Look look_of(CurveKind kind, bool heard) {
	const float half = (float)DP(1) * 0.55f * (heard ? 1.35f : 1.0f), light = heard ? 1.0f : AHEAD;
	return kind == CURVE_SCOPE ? (Look){half, light, 0.0f, 0.2f} : (Look){half, light, heard ? 0.62f : 0.34f, 0.22f};
}

/* Where the ground is, and how far a curve goes up from it at most */
static float ground_of(const Curves* c) {
	return c->kind == CURVE_MIRROR || c->kind == CURVE_SCOPE ? (float)c->h * 0.5f : (float)(c->h - DP(1));
}
static float reach_of(const Curves* c) {
	return ground_of(c) - (float)DP(2);
}

/* The lower half of a mirror is its fainter image; where it is quiet the two are one line. */
static float image_of(float v) {
	return 1.0f - 0.55f * fminf(1.0f, v * 6.0f);
}

/* ------------------------------------------------------------- by the GPU */

#define STEP 4		  /* pixels from one corner to the next: between them a curve is as good as straight */
#define GLOW_FAR 7.0f /* the light around a line ends before that */
#define PAIRS_MOST (GPU_CORNERS_MOST / 4)

typedef struct {
	GpuCorner corners[PAIRS_MOST * 2];
	int count;
} Strip;

static void set_colour(Uint8 to[4], SpectrumColour c) {
	to[0] = (Uint8)c.r, to[1] = (Uint8)c.g, to[2] = (Uint8)c.b, to[3] = 255;
}

/* The same corner above and below, but for how high they are. `folded`: the heights of the shape count from the other end. */
static void add_pair(Strip* s, const Curves* c, GpuCorner corner, float above, float below, bool folded) {
	if (s->count + 2 > PAIRS_MOST * 2)
		return;
	const float heights[2] = {fmaxf(0.0f, above), below}, top = corner.y;
	for (int i = 0; i < 2; i++) {
		corner.v[0] = heights[i];
		corner.y = top + (folded ? (float)c->h - heights[i] : heights[i]);
		s->corners[s->count++] = corner;
	}
}

static void line_part(Strip* s, const Curves* c, float x, float y, float from, float to, bool heard, bool folded) {
	const float ground = ground_of(c), reach = reach_of(c), across = (float)(c->w - 1);
	const int steps = (int)ceilf((to - from) / STEP);
	for (int i = 0; i <= steps; i++) {
		const float at = i < steps ? from + (float)(i * STEP) : to, t = fmaxf(0.0f, fminf(1.0f, (at - 0.5f) / across));
		const float before = height_at(c, fmaxf(0.0f, t - (float)STEP / across)), after = height_at(c, fminf(1.0f, t + (float)STEP / across)), v = height_at(c, t);
		const float slope = (after - before) * reach / (float)(STEP * 2);
		GpuCorner corner = {x + at, y, {0.0f, ground - v * reach, 1.0f / sqrtf(1.0f + slope * slope), ground, folded ? image_of(v) : 1.0f}, {{0}}};
		set_colour(corner.colours[0], colour_of(c, t, heard));
		add_pair(s, c, corner, ground - fmaxf(v, fmaxf(before, after)) * reach - GLOW_FAR, c->kind == CURVE_MIRROR ? floorf(ground) : (float)c->h, folded);
	}
}

static void veils_part(Strip* s, const Curves* c, float x, float y, float from, float to, bool heard) {
	const float ground = ground_of(c), reach = reach_of(c);
	const int steps = (int)ceilf((to - from) / STEP);
	for (int i = 0; i <= steps; i++) {
		const float at = i < steps ? from + (float)(i * STEP) : to, t = fmaxf(0.0f, fminf(1.0f, (at - 0.5f) / (float)(c->w - 1)));
		GpuCorner corner = {x + at, y, {0.0f, 0.0f, 0.0f, 0.0f, ground}, {{0}}};
		float highest = ground;
		for (int k = 0; k < VEILS; k++) {
			corner.v[1 + k] = ground - veil_at(c, k, t) * reach;
			highest = fminf(highest, corner.v[1 + k]);
			set_colour(corner.colours[k], colour_of(c, t * 0.5f + (float)k * 0.25f, heard));
		}
		add_pair(s, c, corner, highest - (float)STEP, (float)c->h, false); /* a neighbour may be higher */
	}
}

/* One piece for each part of the trace, with a slope of its own: it has corners where it turns. */
static void scope_part(Strip* s, const Curves* c, float x, float y, float from, float to, bool heard) {
	const float middle = ground_of(c), reach = reach_of(c), wide = (float)(c->w - 1) / (float)(SOUND_EAR_POINTS - 1);
	for (int i = 0; i + 1 < SOUND_EAR_POINTS; i++) {
		const float x0 = (float)i * wide + 0.5f, x1 = x0 + wide, y0 = middle - trace_at(c, i) * reach, y1 = middle - trace_at(c, i + 1) * reach;
		if (x1 <= from || x0 >= to)
			continue;
		/* what is steep is a stroke from one column to the next, as the processor paints it */
		const float slope = (y1 - y0) / wide, stroke = fabsf(slope) * 0.5f;
		const float ends[2] = {fmaxf(x0, from), fminf(x1, to)};
		for (int k = 0; k < 2; k++) {
			GpuCorner corner = {x + ends[k], y, {0.0f, y0 + (ends[k] - x0 - 0.5f) * slope, 1.0f, stroke, 1.0f}, {{0}}};
			set_colour(corner.colours[0], colour_of(c, ends[k] / (float)c->w, heard));
			add_pair(s, c, corner, fminf(y0, y1) - stroke * 2.0f - GLOW_FAR, fminf((float)c->h, fmaxf(y0, y1) + stroke * 2.0f + GLOW_FAR), false);
		}
	}
}

bool Curves_list(const Curves* c, int x, int y, Uint8 alpha) {
	static Strip strip;
	const float parts[2][2] = {{0.0f, (float)c->heard}, {(float)c->heard, (float)c->w}};
	if (!Gpu_can(GPU_SHAPES))
		return false;
	for (int i = 0; i < 2; i++) {
		const float from = parts[i][0], to = parts[i][1];
		const Look look = look_of(c->kind, i == 0);
		const float set[4] = {look.half, look.light, look.under, look.glow};
		if (to - from < 0.5f)
			continue;
		for (int folded = 0; folded <= (c->kind == CURVE_MIRROR); folded++) {
			strip.count = 0;
			if (c->kind == CURVE_VEILS)
				veils_part(&strip, c, (float)x, (float)y, from, to, i == 0);
			else if (c->kind == CURVE_SCOPE)
				scope_part(&strip, c, (float)x, (float)y, from, to, i == 0);
			else
				line_part(&strip, c, (float)x, (float)y, from, to, i == 0, folded);
			(void)Gpu_addShape(c->kind == CURVE_VEILS ? GPU_VEILS : GPU_LINE, strip.corners, strip.count, set, alpha);
		}
	}
	return true;
}

/* ------------------------------------------------------------- by the processor */

static uint32_t* row_of(SDL_Surface* s, int y) {
	return (uint32_t*)((uint8_t*)s->pixels + (size_t)y * s->pitch);
}

static uint32_t with_alpha(SpectrumColour c, float alpha) {
	return (uint32_t)(255.0f * fmaxf(0.0f, fminf(1.0f, alpha)) + 0.5f) << 24 | (uint32_t)c.r << 16 | (uint32_t)c.g << 8 | (uint32_t)c.b;
}

static void paint_line(const Curves* c, SDL_Surface* picture) {
	const bool mirror = c->kind == CURVE_MIRROR;
	const float ground = ground_of(c), reach = reach_of(c);
	const int foot = mirror ? (int)ground : c->h;
	float before = height_at(c, 0.0f);
	for (int x = 0; x < c->w; x++) {
		const float t = (float)x / (float)(c->w - 1), v = height_at(c, t), top = ground - v * reach;
		const Look look = look_of(c->kind, x < c->heard);
		const SpectrumColour colour = colour_of(c, t, x < c->heard);
		/* a steep line covers more of a column: measure across it */
		const float slope = (v - before) * reach, across = 1.0f / sqrtf(1.0f + slope * slope);
		before = v;
		for (int y = (int)fmaxf(0.0f, top - 6.0f); y < foot; y++) {
			const float d = (float)y + 0.5f - top, off = fabsf(d) * across;
			const float line = fmaxf(0.0f, fminf(1.0f, look.half + 0.5f - off)), glow = look.glow * fmaxf(0.0f, 1.0f - off / 6.0f);
			const float body = d > 0.0f ? look.under * (1.0f - d / fmaxf(1.0f, ground - top)) : 0.0f;
			const float alpha = look.light * fmaxf(line, fmaxf(glow, body));
			row_of(picture, y)[x] = with_alpha(colour, alpha);
			if (mirror)
				row_of(picture, c->h - 1 - y)[x] = with_alpha(colour, image_of(v) * alpha);
		}
	}
}

static void paint_veils(const Curves* c, SDL_Surface* picture) {
	const float ground = ground_of(c), reach = reach_of(c);
	for (int x = 0; x < c->w; x++) {
		const float t = (float)x / (float)(c->w - 1);
		const Look look = look_of(c->kind, x < c->heard);
		float top[VEILS], highest = ground;
		SpectrumColour colours[VEILS];
		for (int k = 0; k < VEILS; k++) {
			top[k] = ground - veil_at(c, k, t) * reach;
			colours[k] = colour_of(c, t * 0.5f + (float)k * 0.25f, x < c->heard);
			highest = fminf(highest, top[k]);
		}
		for (int y = (int)fmaxf(0.0f, highest); y < c->h; y++) {
			float left = 1.0f, red = 0.0f, green = 0.0f, blue = 0.0f;
			for (int k = 0; k <= VEILS; k++) {
				const SpectrumColour* p = &colours[k % VEILS];
				float a;
				if (k == VEILS) { /* the timeline: on the ground a line is left of all of them */
					a = (float)y >= ground - 1.0f ? 0.8f * left : 0.0f;
				} else { /* brightest at its hem, which is soft */
					const float d = (float)y + 0.5f - top[k], up = 1.0f - fminf(1.0f, d / fmaxf(1.0f, ground - top[k]));
					a = d > 0.0f ? fminf(1.0f, d * 0.5f) * (0.16f + 0.5f * up * up) * left : 0.0f;
				}
				red += p->r * a, green += p->g * a, blue += p->b * a;
				left -= a;
			}
			const float a = 1.0f - left;
			if (a > 0.004f)
				row_of(picture, y)[x] = with_alpha((SpectrumColour){fminf(255.0f, red / a), fminf(255.0f, green / a), fminf(255.0f, blue / a)}, a * look.light);
		}
	}
}

static void paint_scope(const Curves* c, SDL_Surface* picture) {
	const float middle = ground_of(c), reach = reach_of(c);
	float before = middle;
	for (int x = 0; x < c->w; x++) {
		const float t = (float)x / (float)(c->w - 1), at = t * (float)(SOUND_EAR_POINTS - 1);
		const int i = (int)at < SOUND_EAR_POINTS - 2 ? (int)at : SOUND_EAR_POINTS - 2;
		const float v = trace_at(c, i) + (trace_at(c, i + 1) - trace_at(c, i)) * (at - (float)i), y1 = middle - v * reach;
		const Look look = look_of(c->kind, x < c->heard);
		const SpectrumColour colour = colour_of(c, t, x < c->heard);
		/* from the last point to this one: what is steep is a stroke, not a gap */
		const float low = fminf(before, y1), high = fmaxf(before, y1);
		before = y1;
		for (int y = (int)fmaxf(0.0f, low - 6.0f); y < (int)fminf((float)c->h, high + GLOW_FAR); y++) {
			const float d = (float)y + 0.5f, off = d < low ? low - d : d > high ? d - high
																				: 0.0f;
			row_of(picture, y)[x] = with_alpha(colour, look.light * fmaxf(fmaxf(0.0f, fminf(1.0f, look.half + 0.5f - off)), look.glow * fmaxf(0.0f, 1.0f - off / 6.0f)));
		}
	}
}

void Curves_paint(const Curves* c, SDL_Surface* picture) {
	SDL_FillRect(picture, NULL, 0);
	if (c->kind == CURVE_VEILS)
		paint_veils(c, picture);
	else if (c->kind == CURVE_SCOPE)
		paint_scope(c, picture);
	else
		paint_line(c, picture);
}
