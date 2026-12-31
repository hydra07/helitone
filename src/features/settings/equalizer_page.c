#include "equalizer_page.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "equalizer.h"
#include "nxui/app/ui_effects.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_sprites.h"

static UIPicture picture;
static SDL_Rect at;
static int band = 4;

static const char* name_of(EqualizerWay way) {
	return way == EQUALIZER_SPEAKER ? N_("Speaker") : way == EQUALIZER_WIRE ? N_("Headphones and DAC")
																			: N_("Bluetooth");
}

static float between(float v, float low, float high) {
	return fmaxf(low, fminf(high, v));
}

static void text_at(SDL_Surface* s, TTF_Font* face, const char* text, SDL_Color color, int middle, int y) {
	SDL_Surface* t = Text_render(face, text, color);
	if (t)
		SDL_BlitSurface(t, NULL, s, &(SDL_Rect){middle - t->w / 2, y, 0, 0});
	SDL_FreeSurface(t);
}

/* The curve, two pixels strong and smooth at its edges. The picture is empty under it, but for glass. */
static void draw_curve(SDL_Surface* s, const SoundShape* shape, SDL_Rect area, float most, SDL_Color c) {
	const float half = (float)DP(1), ends = logf(Equalizer_hz[EQUALIZER_BANDS - 1] / Equalizer_hz[0]);
	const int step = area.w / EQUALIZER_BANDS;
	float before = 0.0f;
	for (int x = 0; x < area.w; x++) {
		const float part = ((float)x - (float)step * 0.5f) / (float)(area.w - step);
		const float hz = between(Equalizer_hz[0] * expf(part * ends), 20.0f, 20000.0f);
		const float y = (float)area.y + (float)area.h * 0.5f * (1.0f - between(SoundShape_responseAt(shape, hz, 48000) / most, -1.0f, 1.0f));
		const float slope = x ? fabsf(y - before) : 0.0f, thick = half * sqrtf(1.0f + slope * slope);
		before = y;
		for (int row = (int)(y - thick - 1); row <= (int)(y + thick + 1); row++) {
			const float cover = between(thick + 0.5f - fabsf((float)row + 0.5f - y), 0.0f, 1.0f);
			if (row < 0 || row >= s->h || cover <= 0.0f)
				continue;
			uint32_t* p = (uint32_t*)((uint8_t*)s->pixels + row * s->pitch) + area.x + x;
			if ((*p >> 24) < (uint32_t)(cover * 255.0f)) {
				const uint32_t a = (uint32_t)(cover * 255.0f);
				*p = a << 24 | (uint32_t)c.r * a / 255 << 16 | (uint32_t)c.g * a / 255 << 8 | (uint32_t)c.b * a / 255;
			}
		}
	}
}

static void paint(SDL_Surface* s, EqualizerWay way) {
	static const char* const words[EQUALIZER_BANDS] = {"31", "62", "125", "250", "500", "1k", "2k", "4k", "8k", "16k"};
	const UIKitPalette* p = UIKit_palette();
	char name[128], db[16];
	SoundShape shape;
	Equalizer_name(way, name, sizeof(name));
	Equalizer_shape(way, &shape);
	const int pad = DP(8), title = TTF_FontHeight(font.medium), small = TTF_FontHeight(font.tiny);
	UIKit_drawPanel(s, (SDL_Rect){0, 0, s->w, s->h}, DP(12));
	(void)UIApp_drawTextFit(s, font.medium, name, p->text, pad * 2, pad, s->w * 3 / 5);
	(void)UIApp_drawTextRightFit(s, font.small, T(name_of(way)), p->text2, s->w - pad * 2, pad + (title - TTF_FontHeight(font.small)) / 2, s->w / 3);
	const SDL_Rect area = {pad, pad * 2 + title + small, s->w - pad * 2, s->h - pad * 4 - title - small * 2};
	const int step = area.w / EQUALIZER_BANDS, bar = clamp(step / 5, DP(4), DP(9)), middle = area.y + area.h / 2;
	for (int i = 0; i < EQUALIZER_BANDS; i++) {
		const float value = between(SoundShape_responseAt(&shape, Equalizer_hz[i], 48000), -(float)EQUALIZER_MOST_DB, (float)EQUALIZER_MOST_DB);
		const int x = area.x + step * i + step / 2, far = (int)lroundf(fabsf(value) / EQUALIZER_MOST_DB * (float)area.h * 0.5f);
		const bool chosen = i == band;
		if (chosen)
			UIKit_drawPill(s, (SDL_Rect){x - step / 2 + DP(1), area.y - small - pad / 2, step - DP(2), area.h + small * 2 + pad}, DP(8));
		UIEffects_drawTint(s, (SDL_Rect){x - bar / 2, area.y, bar, area.h}, bar / 2, p->text.r, p->text.g, p->text.b, 28, false);
		UIEffects_drawTint(s, (SDL_Rect){x - bar / 2, value > 0 ? middle - far - bar / 2 : middle - bar / 2, bar, far + bar}, bar / 2, p->text.r, p->text.g, p->text.b, chosen ? 255 : 150, false);
		text_at(s, font.tiny, words[i], chosen ? p->text : p->text3, x, area.y + area.h + pad / 4);
		if (chosen) {
			snprintf(db, sizeof(db), "%+d", (int)lroundf(value));
			text_at(s, font.tiny, lroundf(value) ? db : "0", p->text, x, area.y - small - pad / 4);
		}
	}
	draw_curve(s, &shape, area, EQUALIZER_MOST_DB, p->progress_fill);
}

static void list(void) {
	UISprites_add(picture.surface, NULL, at, 1.0f, NULL);
}

static void show(SDL_Surface* screen, StatusSign sign) {
	static char* hints[] = {"B", "BACK", "L1/R1", "SOUND", "X", "FLAT", "UP/DOWN", "CHANGE", NULL};
	const EqualizerWay way = Equalizer_wayNow();
	UIApp_beginPage(screen, "Equalizer", sign);
	const int top = UIKit_contentTop(), side = DP(DP_EDGE);
	at = (SDL_Rect){side, top, screen->w - side * 2, screen->h - top - UIKit_hintStripHeight() - DP(8)};
	uint64_t key = UISprites_key(0x65710000u + (uint64_t)band * 16u + (uint64_t)way, UILanguage_code());
	key = key * 0x100000001b3ull ^ Equalizer_stamp() ^ (uint64_t)at.w << 32 ^ (uint64_t)at.h << 48;
	SDL_Surface* s = UIPicture_begin(&picture, key, at.w, at.h);
	if (s) {
		paint(s, way);
		UIPicture_done(&picture, key, s);
	}
	UISprites_show(list, UI_SPRITES_CARDS);
	UIKit_renderHintStrip(screen, hints);
	UIApp_presentFrame(screen);
}

PageEnd EqualizerPage_run(SDL_Surface* screen) {
	StatusSign sign = STATUS_NONE;
	PageEnd end = PAGE_BACK;
	bool dirty = true;
	EqualizerWay shown = Equalizer_wayNow();
	Equalizer_look();
	while (1) {
		Keys_poll();
		const PageInput global = Page_input(screen, &sign, 0, NULL, 0, false);
		dirty |= global.dirty;
		if (global.leave) {
			end = PAGE_QUIT;
			break;
		}
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}
		const EqualizerWay way = Equalizer_wayNow();
		const unsigned before = Equalizer_stamp();
		const int to = band + (Keys_wentDown(KEYS_RIGHT) || Keys_repeats(KEYS_RIGHT)) - (Keys_wentDown(KEYS_LEFT) || Keys_repeats(KEYS_LEFT));
		if (Keys_wentDown(KEYS_B))
			break;
		if (to != band && to >= 0 && to < EQUALIZER_BANDS) {
			band = to;
			dirty = true;
		}
		if (Keys_wentDown(KEYS_UP) || Keys_repeats(KEYS_UP))
			Equalizer_turn(way, band, 1);
		else if (Keys_wentDown(KEYS_DOWN) || Keys_repeats(KEYS_DOWN))
			Equalizer_turn(way, band, -1);
		else if (Keys_wentDown(KEYS_L1) || Keys_wentDown(KEYS_R1))
			Equalizer_step(way, Keys_wentDown(KEYS_R1) ? 1 : -1);
		else if (Keys_wentDown(KEYS_X))
			Equalizer_flatten(way);
		dirty |= before != Equalizer_stamp() || way != shown;
		shown = way;
		Page_tend(&dirty, &sign);
		if ((dirty || UIApp_pageTransitionNeedsRender()) && !Dark_is()) {
			dirty = false;
			show(screen, sign);
		}
		Page_wait();
	}
	UIPicture_drop(&picture);
	return end;
}
