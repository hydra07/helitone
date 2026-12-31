#include "ui_sleeve.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "platform/platform.h"
#include "settings.h"
#include "page.h"
#include "nxui/app/ui_cover.h"
#include "nxui/app/ui_cover_panel.h"
#include "nxui/app/ui_disc.h"
#include "nxui/app/ui_motion.h"
#include "nxui/app/ui_sprites.h"

#define CHANGE_MS 1250u
#define PAUSED_OUT 0.3f	 /* how far a paused record shows, of a playing one */
#define DIPPED_OUT 0.35f /* the same cover: the record only dips in */
#define TURN 6.28318531f

typedef struct {
	SDL_Surface* sleeve;
	SDL_Surface* record;
	unsigned number; /* no two in a row have the same one, whatever their addresses */
	bool rough;		 /* made of a picture of another size: replaced when the one of this size comes */
} Artwork;

static Artwork current, previous;
static SDL_Surface *sheen, *edge;	/* the light on a record, and the shade of the sleeve it comes out of */
static SDL_Surface* under;			/* the shade a record throws, where the GPU turns it */
static SDL_Surface *shadow, *small; /* sprites: under the sleeve, and the cover beside the lyrics */
static char current_id[24];
static bool has_record;
static int current_side, current_small;

/* One clock for the whole change; the parts take their own share of it. */
static uint32_t change_started;
static bool change_running, change_cover;
static float change_from; /* how far the record showed when it began */
static float direction = 1.0f;
static UIMotionTween playing_out;
static float shown_out, shown_angle, previous_angle;

/* Where the GPU cannot turn a picture (GPU_TURNS): the strip of the page the record shows in, and what is painted there. */
static SDL_Surface* strip;
static struct {
	unsigned record, before; /* Artwork.number, 0 without a record */
	int shows, showed;
	float angle;
	bool lit, turning;
} strip_shows;

typedef struct {
	float out;		  /* the record beside the sleeve, 0..1 */
	float out_before; /* the last record, on its way in */
	float angle;
	float fade; /* the new cover over the last one */
} Pose;

int Sleeve_recordWidth(int side) {
	return side * 27 / 100;
}

static float part(float t, float from, float to) {
	t = (t - from) / (to - from);
	return t < 0.0f ? 0.0f : t > 1.0f ? 1.0f
									  : t;
}

static Pose pose_at(float t, bool cover, float from) {
	if (t >= 1.0f)
		return (Pose){1.0f, 0.0f, 0.0f, 1.0f};
	if (cover) {
		const float out = UIMotion_ease(UI_EASE_OUT_CUBIC, part(t, 0.38f, 1.0f));
		return (Pose){out, from * (1.0f - UIMotion_ease(UI_EASE_IN_OUT_CUBIC, part(t, 0.0f, 0.26f))),
					  direction * TURN * out, part(t, 0.20f, 0.42f)};
	}
	const float in = UIMotion_ease(UI_EASE_IN_OUT_CUBIC, part(t, 0.0f, 0.25f));
	const float out = UIMotion_ease(UI_EASE_OUT_CUBIC, part(t, 0.25f, 1.0f));
	return (Pose){from + (DIPPED_OUT - from) * in + (1.0f - DIPPED_OUT) * out, 0.0f,
				  direction * TURN * UIMotion_ease(UI_EASE_OUT_CUBIC, t), 1.0f};
}

static float change_progress(uint32_t now) {
	if (!change_running)
		return 1.0f;
	const uint32_t elapsed = now - change_started;
	if (elapsed >= CHANGE_MS) {
		change_running = false;
		return 1.0f;
	}
	return (float)elapsed / (float)CHANGE_MS;
}

static void artwork_free(Artwork* artwork) {
	UISprites_dropPicture(&artwork->sleeve);
	UISprites_dropPicture(&artwork->record);
}

static void begin(bool cover, uint32_t now) {
	if (Settings_get(SET_STILL)) {
		change_running = false;
		return;
	}
	change_from = shown_out;
	change_started = now;
	change_cover = cover;
	change_running = true;
}

void Sleeve_nextTrack(bool backwards) {
	direction = backwards ? -1.0f : 1.0f;
	if (current.sleeve)
		begin(false, UIMotion_now());
}

bool Sleeve_hasArtwork(void) {
	return current.sleeve != NULL;
}

void Sleeve_release(void) {
	/* the light and the shade stay: they depend on the size alone */
	artwork_free(&current);
	artwork_free(&previous);
	UISprites_dropPicture(&strip);
	UISprites_dropPicture(&small);
	UISprites_dropPicture(&shadow);
	current_id[0] = '\0';
	change_running = false;
	shown_out = 0.0f;
	playing_out.initialized = false;
}

static int corner(void) {
	return UICoverPanel_radius();
}

/* The sleeve's opening shades what is beside it. */
static SDL_Surface* build_edge(int height) {
	const int width = DP(7);
	SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, width, height, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!s)
		return NULL;
	for (int y = 0; y < height; y++) {
		uint32_t* row = (uint32_t*)((uint8_t*)s->pixels + (size_t)y * s->pitch);
		/* it fades out before the rounded corners */
		const int near = y < height - 1 - y ? y : height - 1 - y;
		const float k = near >= corner() * 2 ? 1.0f : (float)near / (float)(corner() * 2);
		for (int x = 0; x < width; x++) {
			const float t = 1.0f - ((float)x + 0.5f) / (float)width;
			row[x] = (uint32_t)(120.0f * k * t * t + 0.5f) << 24;
		}
	}
	SDL_SetSurfaceBlendMode(s, SDL_BLENDMODE_BLEND);
	return s;
}

/* The cover service hands it out with its corners cut, in this size or, at first, in that
 * of the lists: the GPU stretches it as long. */
static SDL_Surface* sleeve_of(SDL_Surface* source, int side) {
	return source->w == source->h && source->w <= side && source->w >= side * 3 / 4 &&
				   source->format->format == SDL_PIXELFORMAT_ARGB8888
			   ? UICover_share(source)
			   : UICover_rounded(source, side, corner());
}

static bool take_artwork(SDL_Surface* source, const char* id, int side, uint32_t now) {
	SDL_Surface* sleeve = sleeve_of(source, side);
	if (!sleeve)
		return false;
	/* its record, the light on it and the small cover are made in the next frames */
	Pace_boost(200);
	artwork_free(&previous);
	UISprites_dropPicture(&small);
	if (current.sleeve && current_side == side && !Settings_get(SET_STILL)) {
		previous = current;
		previous_angle = shown_angle;
	} else {
		artwork_free(&current);
	}
	if (current_side != side) {
		UISprites_dropPicture(&strip);
		UISprites_dropPicture(&shadow);
	}
	static unsigned count;
	current = (Artwork){sleeve, NULL, ++count ? count : ++count, source->w != side};
	current_side = side;
	snprintf(current_id, sizeof(current_id), "%s", id);
	/* a first cover slides its record out of the sleeve; a change also takes
	 * the last one back */
	begin(true, now);
	return true;
}

/* The rest of a new cover, one part a frame: the record stays in its sleeve for the
 * first third of a change, so no frame has to do everything. False: it is all there. */
static bool finish_artwork(uint32_t now) {
	const int size = current_side * 94 / 100, whole = current.sleeve->w;
	if (has_record && (!edge || edge->h != current_side)) {
		UISprites_dropPicture(&sheen);
		UISprites_dropPicture(&edge);
		UISprites_dropPicture(&under);
		sheen = UIDisc_buildSheen(size);
		edge = build_edge(current_side);
		return edge != NULL;
	}
	if (current.rough && change_progress(now) < 0.3f)
		return true; /* the cover in the page's own size may still come */
	if (has_record && !current.record) {
		/* its print is the middle of the cover, also out of the smaller one of the lists */
		const int middle = whole * size / current_side;
		SDL_Surface* print = whole < current_side ? UICover_scale(current.sleeve,
																  &(SDL_Rect){(whole - middle) / 2, (whole - middle) / 2, middle, middle}, size, size)
												  : NULL;
		current.record = UIDisc_buildVinyl(print ? print : current.sleeve, size);
		SDL_FreeSurface(print);
		return current.record != NULL;
	}
	if (!small && current_small > 0) {
		small = UICover_scale(current.sleeve, NULL, current_small, current_small);
		return small != NULL;
	}
	return false;
}

/* `shows` pixels of a record, right of a sleeve that ends corner() pixels into the strip. */
static void draw_record(SDL_Surface* record, int shows, float angle, bool turning) {
	if (!record || shows <= 0)
		return;
	const int right = corner(), cx = right - record->w / 2 + shows, cy = current_side / 2;
	SDL_SetClipRect(strip, &(SDL_Rect){0, 0, right + shows + DP(5), strip->h});
	UIDisc_drawShadow(strip, cx, cy, record->w, 70);
	if (turning) /* point-sampled inside: far cheaper, and the motion hides it */
		UIDisc_drawFast(strip, record, cx, cy, 1.0f, angle, 255);
	else
		UIDisc_draw(strip, record, cx, cy, 1.0f, angle, 255);
	if (sheen)
		SDL_BlitSurface(sheen, NULL, strip, &(SDL_Rect){cx - sheen->w / 2, cy - sheen->h / 2, 0, 0});
	if (edge)
		SDL_BlitSurface(edge, NULL, strip, &(SDL_Rect){right, 0, 0, 0});
	SDL_SetClipRect(strip, NULL);
}

static void paint_strip(int shows, int showed, float angle, bool turning) {
	const bool lit = sheen && edge;
	const unsigned record = current.record ? current.number : 0, before = previous.record ? previous.number : 0;
	if (strip && strip_shows.record == record && strip_shows.before == before &&
		strip_shows.shows == shows && strip_shows.showed == showed && strip_shows.angle == angle &&
		strip_shows.lit == lit && strip_shows.turning == turning)
		return;
	if (!strip)
		strip = UISprites_beginPicture(corner() + Sleeve_recordWidth(current_side) + DP(5),
									   current_side + DP(6));
	else
		SDL_FillRect(strip, NULL, 0);
	if (!strip)
		return;
	draw_record(previous.record, showed, previous_angle, true);
	draw_record(current.record, shows, angle, turning);
	UISprites_endPicture(strip);
	Gpu_refresh(strip);
	strip_shows.record = record;
	strip_shows.before = before;
	strip_shows.shows = shows;
	strip_shows.showed = showed;
	strip_shows.angle = angle;
	strip_shows.lit = lit;
	strip_shows.turning = turning;
}

/* The shadow a record lies on */
static void make_under(int size) {
	if (!under && (under = UISprites_beginPicture(size + DP(9), size + DP(9)))) {
		UIDisc_drawShadow(under, under->w / 2, under->h / 2, size, 70);
		UISprites_endPicture(under);
	}
}

/* The same as sprites: each picture goes up to the GPU once, and a turn is four corners. `sleeve`: where that is on the page now,
 * `k` how much smaller than it was made. */
static void list_record(SDL_Surface* record, int shows, float angle, SDL_Rect sleeve, float k, float strength) {
	if (!record || shows <= 0)
		return;
	make_under(record->w);
	const float right = (float)(sleeve.x + sleeve.w), cx = right + ((float)shows - (float)record->w * 0.5f) * k, cy = (float)sleeve.y + (float)(current_side / 2) * k;
	const SDL_Rect seen = {(int)lroundf(right - (float)corner() * k), sleeve.y, (int)lroundf((float)(corner() + shows + DP(5)) * k), (int)lroundf((float)(current_side + DP(6)) * k)};
	SDL_Surface* const layers[] = {under, record, sheen};
	for (int i = 0; i < 3; i++) {
		if (!layers[i])
			continue;
		const float side = (float)layers[i]->w * k;
		const SDL_Rect at = {(int)lroundf(cx - side * 0.5f), (int)lroundf(cy - side * 0.5f), (int)lroundf(side), (int)lroundf(side)};
		if (i == 1)
			(void)Gpu_addTurned(Gpu_texture(record), &at, angle, (Uint8)(255.0f * strength + 0.5f), &seen);
		else
			UISprites_add(layers[i], NULL, at, strength, &seen);
	}
	if (edge)
		UISprites_add(edge, NULL, (SDL_Rect){(int)lroundf(right), sleeve.y, (int)lroundf((float)edge->w * k), (int)lroundf((float)edge->h * k)}, strength, &seen);
}

bool Sleeve_set(SDL_Surface* artwork, const char* id, bool keep, bool record, bool playing, int side,
				int small_side) {
	const uint32_t now = UIMotion_now();
	has_record = record;
	const bool some = artwork && artwork->w > 0 && artwork->h > 0 && id && id[0];
	if (some && (strcmp(current_id, id) != 0 || current_side != side))
		(void)take_artwork(artwork, id, side, now);
	else if (some && current.sleeve && current.rough && artwork->w == side) {
		SDL_Surface* sharp = sleeve_of(artwork, side); /* the same one, now in the page's own size */
		if (sharp) {
			UISprites_dropPicture(&current.sleeve);
			UISprites_dropPicture(&small);
			current.sleeve = sharp;
			current.rough = false;
		}
	}
	if (current_small != small_side)
		UISprites_dropPicture(&small);
	current_small = small_side;
	const float target = playing ? 1.0f : PAUSED_OUT;
	if (!playing_out.initialized)
		UIMotion_snap(&playing_out, target);
	UIMotion_retargetLocal(&playing_out, target, now, UI_MOTION_SLOW_MS, UI_EASE_OUT_CUBIC);
	return current.sleeve && current_side == side && (some || keep);
}

static void list_whole(SDL_Surface* picture, SDL_Point middle, float size, float angle, float strength) {
	const SDL_FRect at = {(float)middle.x - size * 0.5f, (float)middle.y - size * 0.5f, size, size};
	if (picture && strength > 0.0f)
		(void)Gpu_addTurnedPart(Gpu_texture(picture), NULL, &at, angle, (Uint8)(255.0f * fminf(1.0f, strength) + 0.5f), NULL);
}

bool Sleeve_listRecord(SDL_Point middle, int side, float angle, float strength) {
	if (!current.record || !Gpu_can(GPU_TURNS))
		return false;
	const float t = change_cover && previous.record ? change_progress(UIMotion_now()) : 1.0f, k = (float)side / (float)current.record->w;
	make_under(current.record->w);
	list_whole(under, middle, under ? (float)under->w * k : 0.0f, 0.0f, strength);
	if (t < 1.0f)
		list_whole(previous.record, middle, (float)side, angle, strength);
	list_whole(current.record, middle, (float)side, angle, strength * t);
	list_whole(sheen, middle, sheen ? (float)sheen->w * k : 0.0f, 0.0f, strength); /* the light stays where it is */
	return true;
}

bool Sleeve_list(SDL_Rect place, float record, float strength) {
	if (!current.sleeve || place.w <= 0)
		return false;
	const uint32_t now = UIMotion_now();
	const bool more = finish_artwork(now);
	const float t = change_progress(now);
	if (t >= 1.0f)
		artwork_free(&previous);
	Pose pose = pose_at(t, change_cover, change_from);
	if (!previous.sleeve)
		pose.fade = 1.0f; /* the first one has nothing to dissolve over */
	const float k = (float)place.w / (float)current_side, width = (float)Sleeve_recordWidth(current_side) * record;
	shown_out = pose.out * UIMotion_value(&playing_out, now);
	shown_angle = pose.angle;

	const int shows = (int)lroundf(shown_out * width), showed = (int)lroundf(pose.out_before * width);
	if (Gpu_can(GPU_TURNS)) {
		list_record(previous.record, showed, previous_angle, place, k, strength);
		list_record(current.record, shows, pose.angle, place, k, strength);
	} else if (shows > 0 || showed > 0) {
		paint_strip(shows, showed, pose.angle, t < 1.0f);
		if (strip)
			UISprites_add(strip, NULL, (SDL_Rect){place.x + place.w - (int)lroundf((float)corner() * k), place.y, (int)lroundf((float)strip->w * k), (int)lroundf((float)strip->h * k)}, strength, NULL);
	}
	if (!shadow)
		shadow = UISprites_roundRect(current_side, current_side, (float)corner(), 0x000000u, 45.0f / 255.0f);
	UISprites_add(shadow, NULL, (SDL_Rect){place.x, place.y + DP(1), place.w, place.h}, strength, NULL);
	if (pose.fade < 1.0f)
		UISprites_add(previous.sleeve, NULL, place, strength, NULL);
	/* shrunk to a third by the GPU it would be coarse: beside the lyrics it is a
	 * picture of that size, which comes in as the sleeve arrives */
	const float left = small ? (float)(place.w - small->w) / (0.15f * (float)(current_side - small->w)) : 1.0f;
	if (left > 0.0f)
		UISprites_add(current.sleeve, NULL, place, pose.fade * strength, NULL);
	if (left < 1.0f)
		UISprites_add(small, NULL, place, pose.fade * strength * (1.0f - (left < 0.0f ? 0.0f : left)), NULL);
	return more || t < 1.0f || UIMotion_isActive(&playing_out, now);
}
