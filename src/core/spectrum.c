#include "spectrum.h"
#include "spectrum_curves.h"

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

typedef SpectrumColour Colour;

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

/* The curves as they are now */
static Curves curves_now(void) {
	const SpectrumType type = current_type;
	return (Curves){.kind = type == SPECTRUM_TYPE_MIRROR ? CURVE_MIRROR : type == SPECTRUM_TYPE_AURORA ? CURVE_VEILS
																	  : type == SPECTRUM_TYPE_SCOPE	   ? CURVE_SCOPE
																									   : CURVE_LINE,
					.w = place.w,
					.h = place.h & ~1,
					.heard = playhead < 0 ? place.w : clamp(playhead - place.x, 0, place.w),
					.seconds = (float)(last_tick % 600000u) * 0.001f,
					.bars = bars,
					.bar_count = bar_count,
					.trace = trace,
					.colour_at = colour_at};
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

/* What has been heard has its colour, what is still to come is white. */
static Colour lit_colour(float t, float heard) {
	const Colour c = colour_at(t);
	return (Colour){255.0f + (c.r - 255.0f) * heard, 255.0f + (c.g - 255.0f) * heard, 255.0f + (c.b - 255.0f) * heard};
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
	if (w < 1 || h < 8)
		return false;
	if (picture || (is_curve(current_type) && Gpu_can(GPU_SHAPES)))
		return true;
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
	const Curves c = curves_now();
	const Uint8 alpha = (Uint8)(255.0f * appear * strength);
	if (!Curves_list(&c, place.x, place.y, alpha) && picture)
		Gpu_add(Gpu_texture(picture), NULL, &(SDL_Rect){place.x, place.y, picture->w, picture->h}, alpha, NULL);
}

static void list_sprites(void) {
	if (!placed || appear * strength <= 0.0f)
		return;
	if (is_curve(current_type) && bar_count) {
		list_curve();
		return;
	}
	if (!picture || is_curve(picture_type))
		return;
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

/* What stands out of the bass of the last second or two, not how loud it is: a song that is loud throughout would only be bright. */
static struct {
	float usual, now;
} pulse;

static bool follow_pulse(const float* bands, int count, float dt) {
	const int low = count / 6 > 2 ? count / 6 : 2;
	float bass = 0.0f;
	for (int i = 0; i < low && i < count; i++)
		bass = fmaxf(bass, bands[i]);
	pulse.usual += (bass - pulse.usual) * fminf(1.0f, dt / 1.2f);
	const float hit = fminf(1.0f, fmaxf(0.0f, bass - pulse.usual) * 2.6f + bass * 0.2f), before = pulse.now;
	pulse.now += (hit - pulse.now) * fminf(1.0f, dt / (hit > pulse.now ? 0.045f : 0.38f));
	pulse.now = pulse.now < 0.004f ? 0.0f : pulse.now;
	return pulse.now > 0.0f || before > 0.0f;
}

float Spectrum_pulse(void) {
	return ticking ? pulse.now : 0.0f;
}

void Spectrum_renderGPU_NoPresent(void) {
	if (!allowed() || !ensure_picture())
		return;
	const uint32_t now = Screen_frameTime();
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
	const bool beats = follow_pulse(target, bands, dt);
	if (bands == half) {
		float side[SOUND_EAR_BANDS];
		memcpy(side, target, sizeof(side));
		for (int i = 0; i < bar_count; i++)
			target[i] = side[i < half ? half - 1 - i : i - (bar_count - half)];
	}
	bars_moving = SoundBar_move(bars, target, bar_count, dt, current_type == SPECTRUM_TYPE_BARS);
	if (current_type == SPECTRUM_TYPE_SCOPE)
		bars_moving = SoundEar_trace(trace, heard, dt) || bars_moving;
	bars_moving = move_colours(dt) || beats || bars_moving;
	appear = fminf(1.0f, appear + dt / 0.3f);
	if (is_curve(current_type) && picture) {
		const Curves c = curves_now();
		Curves_paint(&c, picture);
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
