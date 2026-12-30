#include "name_cover.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "platform/platform.h"
#include "nxui/app/ui_cover.h"
#include "nxui/app/ui_glyphs.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_sprites.h"

/* A list page shows a handful of small ones, the player and Home a large one each. */
#define KEPT 24
#define KEPT_BYTES (4u * 1024u * 1024u)

typedef struct {
	SDL_Surface* picture;
	uint64_t key;
	uint32_t used;
} Kept;

static Kept kept[KEPT];
static uint32_t uses;

uint64_t NameCover_id(const char* name) {
	return UISprites_key(0x6E616D65u, name);
}

/* How many bytes the letter at `c` has; 0 for what is not one. */
static int letter_at(const char* c) {
	const unsigned char* u = (const unsigned char*)c;
	if (u[0] < 0x80)
		return (u[0] >= '0' && u[0] <= '9') || (u[0] >= 'A' && u[0] <= 'Z') || (u[0] >= 'a' && u[0] <= 'z');
	const int length = u[0] >= 0xF0 ? 4 : u[0] >= 0xE0 ? 3
									  : u[0] >= 0xC3   ? 2
													   : 0; /* C2: signs of Latin-1 */
	for (int i = 1; i < length; i++)
		if ((u[i] & 0xC0) != 0x80)
			return 0;
	return length == 3 && u[0] == 0xE2 && u[1] <= 0x81 ? 0 : length; /* dashes and quotes */
}

void NameCover_letters(const char* name, char out[12]) {
	int n = 0;
	bool inside = false;
	for (int words = 0; *name && words < 2;) {
		const int length = letter_at(name);
		if (length > 0 && !inside) {
			memcpy(out + n, name, (size_t)length);
			if (length == 1 && out[n] >= 'a' && out[n] <= 'z')
				out[n] -= 'a' - 'A';
			n += length;
			words++;
		}
		/* "Rock'n'Roll", "Lo-fi" and "100.5" are one word */
		inside = length > 0 || (inside && strchr("'-.", *name));
		name += length > 0 ? length : 1;
	}
	out[n] = '\0';
}

/* ------------------------------------------------------------- painting */

typedef struct {
	float r, g, b;
} Light;

/* A yellow is far brighter than a blue of the same lightness: no colour may be so bright
 * that white letters are hard to read on it. */
#define BRIGHTEST 0.30f

/* `hue` in turns. */
static Light light_of(float hue, float saturation, float lightness) {
	static const float third[3] = {1.0f / 3.0f, 0.0f, 2.0f / 3.0f}; /* where red, green and blue begin */
	const float chroma = (1.0f - fabsf(2.0f * lightness - 1.0f)) * saturation;
	float part[3];
	for (int i = 0; i < 3; i++) {
		float h = hue + third[i];
		h = (h - floorf(h)) * 6.0f;
		const float up = h < 1.0f ? h : h < 3.0f ? 1.0f
									: h < 4.0f	 ? 4.0f - h
												 : 0.0f;
		part[i] = lightness - chroma * 0.5f + chroma * up;
	}
	const float bright = 0.2126f * part[0] * part[0] + 0.7152f * part[1] * part[1] + 0.0722f * part[2] * part[2];
	const float k = 255.0f * (bright > BRIGHTEST ? sqrtf(BRIGHTEST / bright) : 1.0f);
	return (Light){part[0] * k, part[1] * k, part[2] * k};
}

static uint32_t between(Light a, Light b, float t) {
	const float r = a.r + (b.r - a.r) * t, g = a.g + (b.g - a.g) * t, blue = a.b + (b.b - a.b) * t;
	return 0xFF000000u | (uint32_t)(r + 0.5f) << 16 | (uint32_t)(g + 0.5f) << 8 | (uint32_t)(blue + 0.5f);
}

#define RIPPLES 6

/* Two colours from corner to corner, and rings of light going out from below. */
static void paint_ground(SDL_Surface* s, uint64_t name) {
	const int side = s->w;
	const float hue = (float)(name >> 8 & 0xFFFF) / 65536.0f;
	const float turn = (0.08f + 0.10f * (float)(name >> 24 & 0xFF) / 255.0f) * (name >> 32 & 1 ? 1.0f : -1.0f);
	const Light near = light_of(hue, 0.52f, 0.54f), far = light_of(hue + turn, 0.58f, 0.24f);
	uint32_t ramp[256];
	for (int i = 0; i < 256; i++) {
		const float t = (float)i / 255.0f;
		ramp[i] = between(near, far, t * t * (3.0f - 2.0f * t));
	}
	uint8_t wash[1024];
	const uint32_t step = (255u << 16) / (uint32_t)(side * 2 - 1);
	for (int y = 0; y < side; y++) {
		memset(wash, 0, sizeof(wash));
		const float up = (float)(side - y) - 0.5f;
		for (int k = 1; k <= RIPPLES; k++) {
			const float reach = (float)(side * k) * 0.235f, left = reach * reach - up * up;
			if (left <= 0.0f)
				continue;
			const float edge = sqrtf(left);
			const int whole = edge < (float)side ? (int)edge : side;
			for (int x = 0; x < whole; x++)
				wash[x] += 10;
			if (whole < side)
				wash[whole] += (uint8_t)(10.0f * (edge - (float)whole) + 0.5f);
		}
		uint32_t* row = (uint32_t*)((uint8_t*)s->pixels + (size_t)y * s->pitch);
		uint32_t at = (uint32_t)y * step + 0x8000u;
		for (int x = 0; x < side; x++, at += step) {
			const uint32_t c = ramp[at >> 16], w = wash[x], keep = 256u - w;
			row[x] = 0xFF000000u | (((c & 0xFF00FFu) * keep + 0xFF00FFu * w) >> 8 & 0xFF00FFu) |
					 (((c & 0x00FF00u) * keep + 0x00FF00u * w) >> 8 & 0x00FF00u);
		}
	}
}

/* The largest type whose line takes no more than half of the picture. */
static TTF_Font* letters_font(int side) {
	TTF_Font* const fonts[] = {font.xlarge, font.title, font.large, font.medium, font.small, font.tiny};
	const int count = (int)(sizeof(fonts) / sizeof(fonts[0]));
	for (int i = 0; i < count; i++)
		if (fonts[i] && TTF_FontHeight(fonts[i]) <= side * 56 / 100)
			return fonts[i];
	return font.tiny;
}

static void paint_letters(SDL_Surface* s, const char* letters) {
	TTF_Font* f = letters_font(s->w);
	int w = 0;
	Text_measure(f, letters, &w, NULL);
	const int x = (s->w - w) / 2, y = (s->h - TTF_FontHeight(f)) / 2;
	UIApp_drawTextLines(s, f, letters, (SDL_Color){0, 0, 0, 255}, x, y + DP(1), s->w, 1, 60);
	UIApp_drawTextLines(s, f, letters, (SDL_Color){255, 255, 255, 255}, x, y, s->w, 1, 255);
}

static SDL_Surface* make(const char* name, SDL_Surface* glyph, int side, int radius) {
	if (side < 8 || side > 1024)
		return NULL;
	SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, side, side, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!s)
		return NULL;
	paint_ground(s, NameCover_id(name));
	char letters[12] = "";
	if (glyph) {
		const int size = side * 3 / 10 < glyph->h ? side * 3 / 10 : glyph->h; /* never enlarged */
		UIGlyphs_blitSmooth(glyph, s, (SDL_Rect){(side - size) / 2, (side - size) / 2, size, size});
	} else {
		NameCover_letters(name, letters);
	}
	if (letters[0])
		paint_letters(s, letters);
	UICover_maskRounded(s, radius);
	SDL_SetSurfaceBlendMode(s, SDL_BLENDMODE_BLEND);
	return s;
}

/* How wide the longest word is: one that does not fit into a line would be cut in the middle. */
static int longest_word(TTF_Font* f, const char* name) {
	int most = 0;
	for (char word[128]; *name;) {
		const size_t length = strcspn(name, " ");
		int w = 0;
		snprintf(word, sizeof(word), "%.*s", (int)length, name);
		Text_measure(f, word, &w, NULL);
		most = w > most ? w : most;
		name += length + strspn(name + length, " ");
	}
	return most;
}

SDL_Surface* NameCover_named(const char* name, int side) {
	SDL_Surface* s = side < 8 || side > 1024 ? NULL : SDL_CreateRGBSurfaceWithFormat(0, side, side, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!s)
		return NULL;
	paint_ground(s, NameCover_id(name));
	TTF_Font* const fonts[] = {font.large, font.medium, font.small, font.tiny};
	const int pad = side / 11, room = side - pad * 2;
	int size = side > DP(100) ? 0 : 2;
	while (size < 3 && longest_word(fonts[size], name) > room)
		size++;
	TTF_Font* f = fonts[size];
	int w = 0;
	Text_measure(f, name, &w, NULL);
	const int lines = w <= room ? 1 : w <= room * 17 / 10 ? 2
														  : 3,
			  y = side - pad - lines * TTF_FontHeight(f);
	UIApp_drawTextLines(s, f, name, (SDL_Color){0, 0, 0, 255}, pad, y + DP(1), room, lines, 60);
	UIApp_drawTextLines(s, f, name, (SDL_Color){255, 255, 255, 255}, pad, y, room, lines, 255);
	return s;
}

/* ------------------------------------------------------------- the ones kept */

static void let_go(Kept* k) {
	SDL_FreeSurface(k->picture);
	*k = (Kept){0};
}

SDL_Surface* NameCover_get(const char* name, SDL_Surface* glyph, int side, int radius) {
	const uint64_t key = NameCover_id(name) * 31u + ((uint64_t)side << 32 | (uint64_t)radius << 1 | (glyph != NULL));
	uses++;
	for (int i = 0; i < KEPT; i++)
		if (kept[i].picture && kept[i].key == key) {
			kept[i].used = uses;
			return kept[i].picture;
		}
	SDL_Surface* s = make(name, glyph, side, radius);
	if (!s)
		return NULL;
	for (;;) {
		size_t bytes = (size_t)s->h * (size_t)s->pitch;
		int empty = -1, oldest = -1;
		for (int i = 0; i < KEPT; i++) {
			if (!kept[i].picture) {
				empty = i;
				continue;
			}
			bytes += (size_t)kept[i].picture->h * (size_t)kept[i].picture->pitch;
			if (oldest < 0 || uses - kept[i].used > uses - kept[oldest].used)
				oldest = i;
		}
		if (empty >= 0 && (bytes <= KEPT_BYTES || oldest < 0)) {
			kept[empty] = (Kept){s, key, uses};
			return s;
		}
		let_go(&kept[oldest]);
	}
}

void NameCover_release(void) {
	for (int i = 0; i < KEPT; i++)
		if (kept[i].picture)
			let_go(&kept[i]);
}
