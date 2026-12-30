#include "spectrum.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "nxav/sound_ear.h"
#include "playback/playback_service.h"
#include "nxui/app/ui_cover.h"
#include "nxui/app/ui_player_layers.h"
#include "nxui/app/ui_sprites.h"
#include "nxui/app/ui_language.h"

#define SETTINGS_FILE SHARED_PATH "/spectrum_settings.txt"
#define SETTINGS_VERSION 2 /* 1 had no line for it, and only ever wrote white */

typedef struct {
	float r, g, b;
} Colour;

static SpectrumType current_type = SPECTRUM_TYPE_WAVE;
static SpectrumColor current_color = SPECTRUM_COLOR_COVER;
static bool spectrum_visible = true;
static bool suppressed;

static const char* const type_names[] = {N_("Bars"), N_("Line"), N_("Mirror"), N_("Blocks"), N_("Wave"),
										 N_("Pulse"), N_("Comets"), N_("Aurora"), N_("Scope")};
static const char* const color_names[] = {N_("White"), N_("Blue"), N_("Purple"), N_("Rainbow"), N_("Cover")};

/* ------------------------------------------------------------- motion */

static SoundBar bars[SOUND_EAR_BANDS];
static float trace[SOUND_EAR_POINTS]; /* the oscilloscope's line */
static int bar_count;
static bool bars_moving;
static float appear;		  /* 0..1 since this shape came on */
static float strength = 1.0f; /* as the page wants it */
static bool due;			  /* something about it has changed, even while nothing plays */
static uint32_t last_tick;
static bool ticking;

/* ------------------------------------------------------------- colours */

static Colour ends_now[2] = {{242, 244, 248}, {242, 244, 248}}; /* left and right */
static Colour cover_ends[2] = {{242, 244, 248}, {242, 244, 248}};
static char cover_id[24];

static Colour mix(Colour a, Colour b, float t) {
	return (Colour){a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
}

static void colour_goal(Colour out[2]) {
	switch (current_color) {
	case SPECTRUM_COLOR_BLUE:
		out[0] = (Colour){84, 160, 255};
		out[1] = (Colour){126, 226, 255};
		break;
	case SPECTRUM_COLOR_PURPLE:
		out[0] = (Colour){168, 124, 255};
		out[1] = (Colour){240, 160, 255};
		break;
	case SPECTRUM_COLOR_COVER:
		out[0] = cover_ends[0];
		out[1] = cover_ends[1];
		break;
	default:
		out[0] = out[1] = (Colour){242, 244, 248};
		break;
	}
}

/* A new song brings its colours in, it does not switch to them. True while on the way. */
static bool move_colours(float dt) {
	Colour goal[2];
	colour_goal(goal);
	const float step = 1.0f - expf(-dt / 0.35f);
	float far = 0.0f;
	for (int i = 0; i < 2; i++) {
		ends_now[i] = mix(ends_now[i], goal[i], step);
		far = fmaxf(far, fabsf(ends_now[i].r - goal[i].r) + fabsf(ends_now[i].g - goal[i].g) +
							 fabsf(ends_now[i].b - goal[i].b));
	}
	return far > 2.0f;
}

static Colour rainbow(float t) {
	const float hue = t * 5.0f; /* red to magenta, in sixths of the wheel */
	const float part = hue - floorf(hue), low = 70.0f, high = 255.0f;
	const float up = low + (high - low) * part, down = high - (high - low) * part;
	switch ((int)hue) {
	case 0:
		return (Colour){high, up, low};
	case 1:
		return (Colour){down, high, low};
	case 2:
		return (Colour){low, high, up};
	case 3:
		return (Colour){low, down, high};
	case 4:
		return (Colour){up, low, high};
	default:
		return (Colour){high, low, high};
	}
}

static Colour colour_at(float t) {
	return current_color == SPECTRUM_COLOR_RAINBOW ? rainbow(t) : mix(ends_now[0], ends_now[1], t);
}

SDL_Color Spectrum_accent(void) {
	Colour goal[2];
	colour_goal(goal);
	const Colour c = current_color == SPECTRUM_COLOR_RAINBOW ? rainbow(0.1f) : mix(goal[0], goal[1], 0.1f);
	return (SDL_Color){(Uint8)c.r, (Uint8)c.g, (Uint8)c.b, 255};
}

void Spectrum_setCover(SDL_Surface* cover, const char* id) {
	if (strcmp(cover_id, id) == 0)
		return;
	snprintf(cover_id, sizeof(cover_id), "%s", id);
	SDL_Color found[2] = {{242, 244, 248, 255}, {242, 244, 248, 255}};
	if (cover)
		UICover_accents(cover, found);
	for (int i = 0; i < 2; i++)
		cover_ends[i] = (Colour){found[i].r, found[i].g, found[i].b};
	due = true;
}

/* ------------------------------------------------------------- pictures */

static SDL_Rect place;
static bool placed;
static SDL_Surface* picture; /* what the sprites are cut from, or the painted curve */
static SpectrumType picture_type;
static int bar_width;
static int playhead = -1; /* where the song is, on the page */

#define LINE_H (DP(1) + 2) /* of the page's own timeline, when there is no shape */
#define AHEAD 0.24f		   /* the light of what is still to come; where it is loud, up to */
#define AHEAD_LOUD 0.40f

/* Three fifths of a wave go up. */
static int line_in(SpectrumType type, int h) {
	return type == SPECTRUM_TYPE_WAVE ? h * 62 / 100 : type == SPECTRUM_TYPE_MIRROR || type == SPECTRUM_TYPE_PULSE || type == SPECTRUM_TYPE_SCOPE ? h / 2
												   : type == SPECTRUM_TYPE_BARS																	  ? h * 4 / 5
																																				  : h;
}

static bool is_curve(SpectrumType type) {
	return type == SPECTRUM_TYPE_LINE || type == SPECTRUM_TYPE_MIRROR || type == SPECTRUM_TYPE_AURORA || type == SPECTRUM_TYPE_SCOPE;
}

static void drop_picture(void) {
	if (!picture)
		return;
	Gpu_drop(picture);
	SDL_FreeSurface(picture);
	picture = NULL;
}

static uint32_t* row_of(int y) {
	return (uint32_t*)((uint8_t*)picture->pixels + (size_t)y * picture->pitch);
}

static uint32_t with_alpha(uint32_t rgb, float alpha) {
	return (uint32_t)(255.0f * fmaxf(0.0f, fminf(1.0f, alpha)) + 0.5f) << 24 | rgb;
}

/* One upright bar with round ends, white. A bar of any height is its two ends moved
 * together: rows from the top and rows from the bottom. */
static void draw_bar_picture(void) {
	const float r = (float)bar_width * 0.5f;
	const int h = picture->h;
	for (int y = 0; y < h; y++) {
		const float depth = (float)(y < h - 1 - y ? y : h - 1 - y) + 0.5f; /* from the nearer end */
		const float dy = fmaxf(0.0f, r - depth);
		/* brightest at the tip */
		const float shade = 1.0f - 0.34f * fminf(1.0f, depth / ((float)h * 0.4f));
		uint32_t* row = row_of(y);
		for (int x = 0; x < bar_width; x++) {
			const float dx = (float)x + 0.5f - r;
			row[x] = with_alpha(0xFFFFFFu, (r + 0.5f - sqrtf(dx * dx + dy * dy)) * shade);
		}
	}
}

/* A ladder of lights, all of them lit. */
static int block_step(void) {
	return DP(4);
}

static void draw_ladder_picture(void) {
	const int step = block_step(), lit = step - DP(1);
	const float r = fminf((float)lit, (float)bar_width) * 0.32f;
	for (int y = 0; y < picture->h; y++) {
		uint32_t* row = row_of(y);
		const int up = (picture->h - 1 - y) % step; /* the ladder stands on the ground */
		for (int x = 0; x < bar_width; x++) {
			const float dx = fmaxf(0.0f, fabsf((float)x + 0.5f - (float)bar_width * 0.5f) -
											 ((float)bar_width * 0.5f - r));
			const float dy = fmaxf(0.0f, fabsf((float)up + 0.5f - (float)lit * 0.5f) -
											 ((float)lit * 0.5f - r));
			row[x] = with_alpha(0xFFFFFFu, up < lit ? r + 0.5f - sqrtf(dx * dx + dy * dy) : 0.0f);
		}
	}
}

/* A point of light, and under it what it leaves behind: the deeper the fainter. */
static void draw_comet_picture(void) {
	const float r = (float)bar_width * 0.5f;
	for (int y = 0; y < picture->h; y++) {
		uint32_t* row = row_of(y);
		const float depth = (float)y + 0.5f, tail = fmaxf(0.0f, 1.0f - (depth - r) / ((float)picture->h * 0.85f));
		for (int x = 0; x < bar_width; x++) {
			const float dx = (float)x + 0.5f - r, dy = depth - r;
			const float point = r + 0.5f - sqrtf(dx * dx + dy * dy);
			/* the tail gets thinner */
			const float behind = depth > r ? fmaxf(0.0f, fminf(1.0f, r * (0.35f + 0.5f * tail) + 0.5f - fabsf(dx))) * tail * tail * 0.5f : 0.0f;
			row[x] = with_alpha(0xFFFFFFu, fmaxf(fminf(1.0f, point), behind));
		}
	}
}

/* The bars as a smooth line, at `x` of 0..1. */
static float curve_at(float x) {
	const float at = x * (float)(bar_count - 1);
	const int i = (int)at < bar_count - 2 ? (int)at : bar_count - 2;
	const float t = at - (float)i;
	const float p1 = bars[i].level, p2 = bars[i + 1].level;
	const float p0 = i > 0 ? bars[i - 1].level : p1, p3 = i + 2 < bar_count ? bars[i + 2].level : p2;
	const float v = 0.5f * (2.0f * p1 + (p2 - p0) * t + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * t * t +
							(3.0f * p1 - p0 - 3.0f * p2 + p3) * t * t * t);
	/* it leaves and meets the ground at the ends */
	const float edge = fminf(1.0f, fminf(x, 1.0f - x) * 12.0f);
	return fmaxf(0.0f, fminf(1.0f, v)) * edge * (2.0f - edge);
}

/* What has been heard has its colour, what is still to come is white. */
static Colour lit_colour(float t, float heard) {
	const Colour c = colour_at(t);
	return (Colour){255.0f + (c.r - 255.0f) * heard, 255.0f + (c.g - 255.0f) * heard, 255.0f + (c.b - 255.0f) * heard};
}

static void draw_curve_picture(void) {
	const int w = picture->w, h = picture->h;
	const bool mirror = picture_type == SPECTRUM_TYPE_MIRROR;
	const float ground = mirror ? (float)h * 0.5f : (float)(h - DP(1));
	const int foot = mirror ? (int)ground : h;
	const float reach = ground - (float)DP(2), half = (float)DP(1) * 0.55f;
	SDL_FillRect(picture, NULL, 0);
	float before = curve_at(0.0f);
	for (int x = 0; x < w; x++) {
		const float t = (float)x / (float)(w - 1), v = curve_at(t);
		const float heard = playhead < 0 || place.x + x < playhead ? 1.0f : 0.0f;
		const float light = heard > 0.0f ? 1.0f : (AHEAD + AHEAD_LOUD) * 0.5f;
		/* where it is quiet the line and its image are one line */
		const float image = 1.0f - 0.55f * fminf(1.0f, v * 6.0f);
		const Colour c = lit_colour(t, heard);
		const uint32_t rgb = (uint32_t)c.r << 16 | (uint32_t)c.g << 8 | (uint32_t)c.b;
		/* a steep line covers more of a column: measure across it */
		const float slope = (v - before) * reach, across = 1.0f / sqrtf(1.0f + slope * slope);
		const float thick = half * (heard > 0.0f ? 1.35f : 1.0f);
		const float top = ground - v * reach;
		const int first = (int)fmaxf(0.0f, top - 6.0f);
		before = v;
		for (int y = first; y < foot; y++) {
			const float d = (float)y + 0.5f - top, off = fabsf(d) * across;
			const float line = fmaxf(0.0f, fminf(1.0f, thick + 0.5f - off));
			const float glow = 0.22f * fmaxf(0.0f, 1.0f - off / 6.0f);
			const float body = d > 0.0f ? (heard > 0.0f ? 0.62f : 0.34f) * (1.0f - d / fmaxf(1.0f, ground - top)) : 0.0f;
			const float alpha = light * fmaxf(line, fmaxf(glow, body));
			row_of(y)[x] = with_alpha(rgb, alpha);
			if (mirror) /* the lower half is its fainter image */
				row_of(h - 1 - y)[x] = with_alpha(rgb, image * alpha);
		}
	}
}

static uint32_t rgb_of(Colour c) {
	return (uint32_t)c.r << 16 | (uint32_t)c.g << 8 | (uint32_t)c.b;
}

static bool is_heard(int x) {
	return playhead < 0 || place.x + x < playhead;
}

/* Three veils, each of them hanging a little beside the one before and in a colour of its own. They
 * drift, so that something moves in a long note as well. */
static void draw_aurora_picture(void) {
	enum { VEILS = 3 };
	static const float reach[VEILS] = {1.0f, 0.78f, 0.58f}, side[VEILS] = {0.0f, 0.045f, -0.05f};
	const int w = picture->w, h = picture->h;
	const float ground = (float)(h - DP(1)), now = (float)(last_tick % 600000u) * 0.001f;
	const float highest = ground - (float)DP(2);
	SDL_FillRect(picture, NULL, 0);
	for (int x = 0; x < w; x++) {
		const float t = (float)x / (float)(w - 1), heard = is_heard(x) ? 1.0f : 0.0f;
		const float light = heard > 0.0f ? 1.0f : (AHEAD + AHEAD_LOUD) * 0.5f;
		float top[VEILS], r[VEILS], g[VEILS], b[VEILS];
		int first = h;
		for (int k = 0; k < VEILS; k++) {
			const float drift = side[k] + 0.018f * sinf(now * (0.7f + 0.23f * (float)k) + (float)k * 2.1f);
			const float v = curve_at(fmaxf(0.0f, fminf(1.0f, t + drift * sinf((float)M_PI * t))));
			top[k] = ground - v * reach[k] * highest;
			const float across = t * 0.5f + (float)k * 0.25f;
			const Colour c = lit_colour(across > 1.0f ? 1.0f : across, heard);
			r[k] = c.r, g[k] = c.g, b[k] = c.b;
			first = (int)top[k] < first ? (int)top[k] : first;
		}
		for (int y = first > 0 ? first : 0; y < h; y++) {
			float left = 1.0f, red = 0.0f, green = 0.0f, blue = 0.0f;
			for (int k = 0; k < VEILS; k++) {
				const float d = (float)y + 0.5f - top[k], tall = ground - top[k];
				if (d <= 0.0f)
					continue;
				/* brightest at its hem, which is soft; on the ground a line is left of all of them */
				const float hem = fminf(1.0f, d * 0.5f), down = fminf(1.0f, d / fmaxf(1.0f, tall));
				const float a = hem * (0.16f + 0.5f * (1.0f - down) * (1.0f - down)) * left;
				red += r[k] * a, green += g[k] * a, blue += b[k] * a;
				left -= a;
			}
			const float low = (float)y >= ground - 1.0f ? 0.8f : 0.0f; /* the timeline */
			if (low > 0.0f) {
				red += r[0] * low * left, green += g[0] * low * left, blue += b[0] * low * left;
				left -= low * left;
			}
			const float a = 1.0f - left;
			if (a > 0.004f)
				row_of(y)[x] = with_alpha(rgb_of((Colour){fminf(255.0f, red / a), fminf(255.0f, green / a), fminf(255.0f, blue / a)}), a * light);
		}
	}
}

static void draw_scope_picture(void) {
	const int w = picture->w, h = picture->h;
	const float middle = (float)h * 0.5f, reach = middle - (float)DP(2), half = (float)DP(1) * 0.55f;
	SDL_FillRect(picture, NULL, 0);
	float before = 0.0f;
	for (int x = 0; x < w; x++) {
		const float t = (float)x / (float)(w - 1), at = t * (float)(SOUND_EAR_POINTS - 1);
		const int i = (int)at < SOUND_EAR_POINTS - 2 ? (int)at : SOUND_EAR_POINTS - 2;
		const float edge = fminf(1.0f, fminf(t, 1.0f - t) * 10.0f); /* it is tied to the ends */
		const float v = (trace[i] + (trace[i + 1] - trace[i]) * (at - (float)i)) * edge * (2.0f - edge);
		const bool heard = is_heard(x);
		const float light = heard ? 1.0f : (AHEAD + AHEAD_LOUD) * 0.5f, thick = half * (heard ? 1.35f : 1.0f);
		const uint32_t rgb = rgb_of(lit_colour(t, heard ? 1.0f : 0.0f));
		const float y0 = middle - before * reach, y1 = middle - v * reach;
		/* from the last point to this one: what is steep is a stroke, not a gap */
		const float low = fminf(y0, y1), high = fmaxf(y0, y1);
		before = v;
		const int from = (int)fmaxf(0.0f, low - 6.0f), to = (int)fminf((float)h, high + 7.0f);
		for (int y = from; y < to; y++) {
			const float c = (float)y + 0.5f, off = c < low ? low - c : c > high ? c - high
																				: 0.0f;
			const float line = fmaxf(0.0f, fminf(1.0f, thick + 0.5f - off)), glow = 0.2f * fmaxf(0.0f, 1.0f - off / 6.0f);
			row_of(y)[x] = with_alpha(rgb, light * fmaxf(line, glow));
		}
	}
}

/* Everything that depends on the place and the shape. */
static bool ensure_picture(void) {
	/* The firmware takes 128 sprites for the whole page and drops the rest without a word:
	 * a bar on its mirror is three, any other two. In a wide place they get wider. */
	const int most = current_type == SPECTRUM_TYPE_BARS ? 30 : 44;
	int width = DP(3), count = (place.w + DP(5) - width) / DP(5);
	if (count > most) {
		count = most;
		width = (place.w + DP(2)) / count * 3 / 5;
	}
	count = count < 4 ? 4 : count;
	if (count != bar_count) {
		memset(bars, 0, sizeof(bars));
		bar_count = count;
	}
	bar_width = width;
	const int h = place.h & ~1, w = is_curve(current_type) ? place.w : width;
	if (picture && (picture->w != w || picture->h != h || picture_type != current_type))
		drop_picture();
	if (picture)
		return true;
	if (w < 1 || h < 8)
		return false;
	picture = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!picture)
		return false;
	picture_type = current_type;
	if (current_type == SPECTRUM_TYPE_BLOCKS)
		draw_ladder_picture();
	else if (current_type == SPECTRUM_TYPE_COMETS)
		draw_comet_picture();
	else if (!is_curve(current_type))
		draw_bar_picture();
	return true;
}

/* ------------------------------------------------------------- sprites */

/* 1 left of the playhead, 0 right of it; the bar it is on turns from the one to the other. */
static float heard_at(int x) {
	return playhead < 0 ? 1.0f : fminf(1.0f, fmaxf(0.0f, (float)(playhead - x) / (float)bar_width));
}

static float bar_light, bar_heard; /* of the one being listed */

static Colour light_bar(int x, float t, float level) {
	const float heard = heard_at(x), ahead = AHEAD + (AHEAD_LOUD - AHEAD) * fminf(1.0f, level * 1.3f);
	bar_heard = heard;
	bar_light = ahead + (1.0f - ahead) * heard;
	return lit_colour(t, heard);
}

/* What stands out of the row; quiet parts of it do as well once they have been heard. */
static float solid(float alpha) {
	return alpha + (1.0f - alpha) * 0.75f * bar_heard;
}

/* Rows [from, from + h) of the picture at (x, y). */
static void cut(int from, int h, int x, int y, Colour c, float alpha) {
	if (h > 0)
		Gpu_addTinted(Gpu_texture(picture), &(SDL_Rect){0, from, bar_width, h},
					  &(SDL_Rect){x, y, bar_width, h},
					  (Uint8)(255.0f * fminf(1.0f, alpha) * bar_light * appear * strength + 0.5f),
					  (SDL_Color){(Uint8)c.r, (Uint8)c.g, (Uint8)c.b, 255}, NULL);
}

static void list_curve(void) {
	Gpu_add(Gpu_texture(picture), NULL, &(SDL_Rect){place.x, place.y, picture->w, picture->h},
			(Uint8)(255.0f * appear * strength), NULL);
}

static void list_sprites(void) {
	if (!placed || !picture || appear * strength <= 0.0f)
		return;
	if (is_curve(picture_type)) {
		list_curve();
		return;
	}
	const int h = picture->h, line = place.y + line_in(picture_type, place.h);
	for (int i = 0; i < bar_count; i++) {
		const SoundBar* b = &bars[i];
		const float t = (float)i / (float)(bar_count - 1);
		const int x = place.x + (int)(t * (float)(place.w - bar_width) + 0.5f);
		const Colour c = light_bar(x, t, b->level);
		if (picture_type == SPECTRUM_TYPE_PULSE) {
			const int dot = (bar_width + 1) / 2;
			const int up = dot + (int)(b->level * (float)(place.h / 2 - dot) + 0.5f);
			const float alpha = solid(0.6f + 0.4f * fminf(1.0f, b->level * 1.6f));
			cut(0, up, x, line - up, c, alpha);
			cut(h - up, up, x, line, c, alpha);
		} else if (picture_type == SPECTRUM_TYPE_COMETS) {
			const int tall = bar_width + (int)(b->level * (float)(h - bar_width) + 0.5f);
			cut(0, tall, x, line - tall, c, solid(0.7f + 0.3f * b->level));
		} else if (picture_type == SPECTRUM_TYPE_WAVE) {
			/* a dot when it is quiet, else grown up from that and a little less down; the
			 * ends of the row stay lower */
			const float swell = 0.6f + 0.4f * sinf((float)M_PI * (0.1f + 0.8f * t));
			const int dot = (bar_width + 1) / 2, grown = (int)(b->level * swell * (float)(line - place.y - dot) + 0.5f);
			const int up = dot + grown, down = dot + grown * 3 / 5;
			const float alpha = solid(0.6f + 0.4f * fminf(1.0f, b->level * 1.6f));
			cut(0, up, x, line - up, c, alpha);
			cut(h - down, down, x, line, c, alpha);
		} else if (picture_type == SPECTRUM_TYPE_BLOCKS) {
			const int step = block_step(), rungs = (int)(b->level * (float)(h / step) + 0.5f);
			const int lit = (rungs > 1 ? rungs : 1) * step; /* the lowest rung shows how far the song is */
			cut(0, h - lit, x, place.y, c, 0.12f);
			cut(h - lit, lit, x, place.y + h - lit, c, 0.95f);
		} else {
			/* they stand on something that mirrors them */
			const int most = line - place.y;
			const int tall = bar_width + (int)(b->level * (float)(most - bar_width) + 0.5f);
			const int depth = place.y + place.h - line - DP(1), image = tall / 4 < depth ? tall / 4 : depth;
			const int cap = (int)(b->cap * (float)(most - bar_width) + 0.5f) + bar_width + DP(1);
			cut(0, tall, x, line - tall, c, solid(0.62f + 0.38f * b->level));
			cut(h - image, image, x, line + DP(1), c, 0.2f);
			if (b->cap > 0.01f && cap <= most)
				cut(h / 2, DP(1), x, line - cap, c, 1.2f);
		}
	}
}

/* ------------------------------------------------------------- the page's side */

static void save_settings(void) {
	FILE* f = File_begin(SETTINGS_FILE);
	if (!f)
		return;
	fprintf(f, "%d\n%d\n%d\n%d\n", (int)current_type, (int)current_color, spectrum_visible ? 1 : 0,
			SETTINGS_VERSION);
	(void)File_end(f, SETTINGS_FILE, false);
}

static void load_settings(void) {
	FILE* f = fopen(SETTINGS_FILE, "r");
	if (!f)
		return;
	int type = 0, color = 0, visible = 1, version = 1;
	const int found = fscanf(f, "%d\n%d\n%d\n%d\n", &type, &color, &visible, &version);
	fclose(f);
	if (found < 3)
		return;
	if (type >= 0 && type < SPECTRUM_TYPE_COUNT)
		current_type = (SpectrumType)type;
	if (version < SETTINGS_VERSION && color == SPECTRUM_COLOR_WHITE)
		color = SPECTRUM_COLOR_COVER;
	if (color >= 0 && color < SPECTRUM_COLOR_COUNT)
		current_color = (SpectrumColor)color;
	spectrum_visible = visible != 0;
}

static bool allowed(void) {
	PlaybackService* service = PlaybackService_global();
	return placed && spectrum_visible && !suppressed && !PlaybackService_isAudioOnly(service);
}

static bool is_playing(void) {
	PlaybackSnapshot snapshot;
	return PlaybackService_readSnapshot(PlaybackService_global(), &snapshot) &&
		   (snapshot.state == PLAYBACK_STATE_PLAYING || snapshot.state == PLAYBACK_STATE_TRANSITIONING);
}

/* Off the screen; the next frame that is allowed fades it in again. */
static void take_down(void) {
	UISprites_hide(list_sprites);
	appear = 0.0f;
	ticking = false;
}

static void release(void) {
	placed = false;
	take_down();
	drop_picture();
}

void Spectrum_init(void) {
	static bool loaded;
	if (!loaded)
		load_settings();
	loaded = true;
	suppressed = false;
}

void Spectrum_quitNoPresent(void) {
	release();
	SoundEar_close();
	memset(bars, 0, sizeof(bars));
	bars_moving = false;
}

void Spectrum_setPosition(int x, int y, int w, int h) {
	UIPlayerLayers_registerRelease(release);
	if (place.w != w || place.h != h)
		due = true;
	place = (SDL_Rect){x, y, w, h};
	placed = w > 0 && h > 0;
	UISprites_keep(list_sprites);
}

int Spectrum_fitWidth(int w) {
	const int step = DP(5), gap = DP(2);
	return (w + gap) / step * step - gap;
}

int Spectrum_lineY(void) {
	return place.y + (spectrum_visible ? line_in(current_type, place.h) : place.h - LINE_H / 2);
}

void Spectrum_setPlayhead(int x) {
	if (x != playhead && is_curve(current_type))
		due = true; /* it is in the picture */
	playhead = x;
}

void Spectrum_setStrength(float now) {
	strength = now;
}

bool Spectrum_needsRefresh(void) {
	return allowed() && (due || is_playing() || bars_moving || appear < 1.0f || !ticking);
}

void Spectrum_renderGPU_NoPresent(void) {
	if (!allowed() || !ensure_picture())
		return;
	const uint32_t now = SDL_GetTicks();
	/* a page that comes back starts from a normal step */
	const float dt = !ticking ? 0.016f : fminf(0.05f, (float)(now - last_tick) / 1000.0f);
	if (ticking && now == last_tick)
		return;
	last_tick = now;
	ticking = true;
	due = false;
	float target[SOUND_EAR_BANDS] = {0};
	/* with the bass in the middle there are half as many bands, each of them on both sides */
	const int half = (bar_count + 1) / 2, bands = current_type == SPECTRUM_TYPE_PULSE ? half : bar_count;
	const bool heard = is_playing() && SoundEar_listen(target, bands, dt);
	if (!heard)
		memset(target, 0, sizeof(target)); /* between two songs */
	if (bands == half) {
		float side[SOUND_EAR_BANDS];
		memcpy(side, target, sizeof(side));
		for (int i = 0; i < bar_count; i++)
			target[i] = side[i < half ? half - 1 - i : i - (bar_count - half)];
	}
	bars_moving = SoundBar_move(bars, target, bar_count, dt, current_type == SPECTRUM_TYPE_BARS);
	if (current_type == SPECTRUM_TYPE_SCOPE)
		bars_moving = SoundEar_trace(trace, heard, dt) || bars_moving;
	bars_moving = move_colours(dt) || bars_moving;
	appear = fminf(1.0f, appear + dt / 0.3f);
	if (is_curve(current_type)) {
		if (current_type == SPECTRUM_TYPE_AURORA)
			draw_aurora_picture();
		else if (current_type == SPECTRUM_TYPE_SCOPE)
			draw_scope_picture();
		else
			draw_curve_picture();
		Gpu_refresh(picture);
	}
	UISprites_show(list_sprites, UI_SPRITES_CARDS);
}

bool Spectrum_isVisible(void) {
	return spectrum_visible;
}

void Spectrum_setRenderSuppressed(bool now) {
	if (suppressed == now)
		return;
	suppressed = now;
	if (now)
		take_down();
}

void Spectrum_cycleTypeNoPresent(void) {
	/* Wave is the first of the round but the last of the enum, which files keep. */
	static const SpectrumType order[] = {SPECTRUM_TYPE_WAVE, SPECTRUM_TYPE_PULSE, SPECTRUM_TYPE_BARS, SPECTRUM_TYPE_COMETS,
										 SPECTRUM_TYPE_BLOCKS, SPECTRUM_TYPE_LINE, SPECTRUM_TYPE_AURORA, SPECTRUM_TYPE_MIRROR, SPECTRUM_TYPE_SCOPE};
	int at = 0;
	while (order[at] != current_type)
		at++;
	if (!spectrum_visible) {
		spectrum_visible = true;
		current_type = order[0];
	} else if (at + 1 < SPECTRUM_TYPE_COUNT) {
		current_type = order[at + 1];
	} else {
		spectrum_visible = false;
		take_down();
	}
	/* the new shape fades in, whether anything plays or not */
	due = true;
	appear = 0.0f;
	save_settings();
}

const char* Spectrum_getTypeName(void) {
	return type_names[current_type];
}

SpectrumColor Spectrum_getColor(void) {
	return current_color;
}

void Spectrum_setColor(SpectrumColor color) {
	if (color < 0 || color >= SPECTRUM_COLOR_COUNT || color == current_color)
		return;
	current_color = color;
	due = true;
	save_settings();
}

const char* Spectrum_getColorName(void) {
	return color_names[current_color];
}
