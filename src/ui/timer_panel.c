#include "timer_panel.h"

#include <math.h>
#include <stdio.h>
#include <time.h>

#include "platform/platform.h"
#include "sleep_timer.h"
#include "nxui/app/ui_action_sheet.h"
#include "nxui/app/ui_effects.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_layout.h"
#include "nxui/app/ui_motion.h"
#include "nxui/app/ui_player_layers.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_sprites.h"
#include "nxui/app/ui_tokens.h"

static struct {
	bool open, leaves, was_on;
	int choice; /* 1.. of SleepTimer_choices() */
	int page_w, page_h;
	SDL_Rect rest;		  /* where it lies */
	SDL_Rect rail;		  /* on it */
	int number_y, line_y; /* the lines that change, on it */
	int asleep_at;		  /* the minute the last line was painted for */
	SDL_Surface *scrim, *body, *track, *knob;
	UIPicture number, line;
	UIMotionTween in, at; /* at: of the knob, in choices */
	uint32_t closed_at;
} panel;

void TimerPanel_drawMoon(SDL_Surface* picture, int x, int y, int size, SDL_Color color) {
	SDL_Surface* moon = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_ARGB8888);
	const float r = (float)size * 0.46f, c = (float)size * 0.5f;
	const float bite = r * 0.86f, bx = c + r * 0.52f, by = c - r * 0.42f; /* what is not of it */
	for (int j = 0; moon && j < size; j++) {
		uint32_t* row = (uint32_t*)((uint8_t*)moon->pixels + (size_t)j * moon->pitch);
		for (int i = 0; i < size; i++) {
			const float px = (float)i + 0.5f, py = (float)j + 0.5f;
			const float in = r + 0.5f - hypotf(px - c, py - c), out = hypotf(px - bx, py - by) - bite + 0.5f;
			const float a = fminf(fmaxf(0.0f, fminf(1.0f, in)), fmaxf(0.0f, fminf(1.0f, out)));
			row[i] = (uint32_t)(a * (float)color.a + 0.5f) << 24 | (uint32_t)color.r << 16 | (uint32_t)color.g << 8 | color.b;
		}
	}
	if (moon) {
		SDL_SetSurfaceBlendMode(moon, SDL_BLENDMODE_BLEND);
		SDL_BlitSurface(moon, NULL, picture, &(SDL_Rect){x, y, 0, 0});
	}
	SDL_FreeSurface(moon);
}

static void list_panel(void);

static void drop_panel(void) {
	UISprites_hide(list_panel);
	UISprites_dropPicture(&panel.scrim);
	UISprites_dropPicture(&panel.body);
	UISprites_dropPicture(&panel.track);
	UISprites_dropPicture(&panel.knob);
	UIPicture_drop(&panel.number);
	UIPicture_drop(&panel.line);
	panel.open = panel.leaves = false;
}

/* It stays over whatever page is there, unless it is on its way out. */
static void page_ends(void) {
	if (panel.leaves)
		drop_panel();
}

static void paint_body(void) {
	const UIKitPalette* p = UIKit_palette();
	const int inner = DP(16), medium = TTF_FontHeight(font.medium), foot = UIKit_hintStripHeight(), moon = DP(13);
	SDL_Surface* s = UISprites_beginPicture(panel.rest.w, panel.rest.h);
	if (!s)
		return;
	UIDialog_paintPanel(s);
	TimerPanel_drawMoon(s, inner, inner + (medium - moon) / 2, moon, p->text);
	UIApp_drawTextFit(s, font.medium, T("Sleep Timer"), p->text, inner + moon + DP(6), inner, s->w / 2);
	/* the ends of the rail, and a point for each length */
	char least[24], most[24];
	const int last = SleepTimer_choices() - 1, y = panel.rail.y + DP(9);
	int w = 0;
	SleepTimer_name(1, least, sizeof(least));
	SleepTimer_name(last, most, sizeof(most));
	Text_measure(font.tiny, most, &w, NULL);
	UIApp_drawTextFit(s, font.tiny, least, p->text3, panel.rail.x, y, s->w / 3);
	UIApp_drawTextFit(s, font.tiny, most, p->text3, panel.rail.x + panel.rail.w - w, y, w + 1);
	char* off[] = {"B", "BACK", "X", "TURN OFF", "A", "SET", NULL};
	char* on[] = {"B", "BACK", "A", "SET", NULL};
	SDL_Surface* strip = UISprites_beginPicture(s->w, foot);
	if (strip) {
		UIKit_paintHintStrip(strip, panel.was_on ? off : on);
		UISprites_endPicture(strip);
		SDL_SetSurfaceBlendMode(strip, SDL_BLENDMODE_BLEND);
		SDL_BlitSurface(strip, NULL, s, &(SDL_Rect){0, s->h - foot - DP(4), 0, 0});
		SDL_FreeSurface(strip);
	}
	UISprites_endPicture(s);
	panel.body = s;
}

/* "45 min", "1:30 h": the number large and what it counts beside it. */
static void paint_number(void) {
	const UIKitPalette* p = UIKit_palette();
	const int minutes = SleepTimer_length(panel.choice), w = panel.rest.w, h = TTF_FontHeight(font.xlarge);
	char number[16];
	const char* unit = minutes < 60 ? T("min") : minutes % 60 ? T("h")
											 : minutes == 60  ? T("hour")
															  : T("hours");
	if (minutes >= 60 && minutes % 60)
		snprintf(number, sizeof(number), "%d:%02d", minutes / 60, minutes % 60);
	else
		snprintf(number, sizeof(number), "%d", minutes < 60 ? minutes : minutes / 60);
	const uint64_t key = UISprites_key(UISprites_key(UILanguage_stamp(), number), unit);
	SDL_Surface* s = UIPicture_begin(&panel.number, key, w, h);
	if (!s)
		return;
	int number_w = 0, unit_w = 0;
	const int gap = DP(5);
	Text_measure(font.xlarge, number, &number_w, NULL);
	Text_measure(font.medium, unit, &unit_w, NULL);
	const int x = (w - number_w - gap - unit_w) / 2;
	UIApp_drawTextFit(s, font.xlarge, number, p->text, x, 0, number_w + 1);
	UIApp_drawTextFit(s, font.medium, unit, p->text2, x + number_w + gap,
					  TTF_FontAscent(font.xlarge) - TTF_FontAscent(font.medium), unit_w + 1);
	UIPicture_done(&panel.number, key, s);
}

/* When that is; and while it counts, what is left. */
static void paint_line(void) {
	const time_t then = time(NULL) + SleepTimer_length(panel.choice) * 60;
	struct tm at;
	char clock[16], line[128];
	localtime_r(&then, &at);
	const int hour = Look_clock24() ? at.tm_hour : (at.tm_hour + 11) % 12 + 1;
	snprintf(clock, sizeof(clock), "%d:%02d%s", hour, at.tm_min, Look_clock24() ? "" : at.tm_hour < 12 ? " AM"
																									   : " PM");
	snprintf(line, sizeof(line), T("The music stops and the device sleeps at %s"), clock);
	panel.asleep_at = at.tm_hour * 60 + at.tm_min;
	const uint64_t key = UISprites_key(UILanguage_stamp(), line);
	SDL_Surface* s = UIPicture_begin(&panel.line, key, panel.rest.w, TTF_FontHeight(font.small));
	if (!s)
		return;
	int w = 0;
	const int room = s->w - DP(20);
	Text_measure(font.small, line, &w, NULL);
	w = w < room ? w : room;
	UIApp_drawTextFit(s, font.small, line, UIKit_palette()->text2, (s->w - w) / 2, 0, w + 1);
	UIPicture_done(&panel.line, key, s);
}

static void list_panel(void) {
	const uint32_t now = UIMotion_now();
	const float in = UIMotion_value(&panel.in, now);
	if (panel.leaves && !UIMotion_isActive(&panel.in, now)) {
		drop_panel();
		UISprites_again();
		return;
	}
	const UIKitPalette* p = UIKit_palette();
	const SDL_Rect r = {panel.rest.x, panel.rest.y + (int)lroundf((1.0f - in) * (float)(panel.page_h - panel.rest.y)), panel.rest.w, panel.rest.h};
	UISprites_add(panel.scrim, NULL, (SDL_Rect){0, 0, panel.page_w, panel.page_h}, (p->light ? 0.35f : 0.5f) * in, NULL);
	UIDialog_listPanel(r, 1.0f);
	UISprites_add(panel.body, NULL, r, 1.0f, NULL);
	if (panel.number.surface)
		UISprites_add(panel.number.surface, NULL, (SDL_Rect){r.x, r.y + panel.number_y, panel.number.surface->w, panel.number.surface->h}, 1.0f, NULL);
	if (panel.line.surface)
		UISprites_add(panel.line.surface, NULL, (SDL_Rect){r.x, r.y + panel.line_y, panel.line.surface->w, panel.line.surface->h}, 1.0f, NULL);
	if (panel.track && panel.knob) {
		const int last = SleepTimer_choices() - 1, middle = r.y + panel.rail.y + panel.rail.h / 2;
		const SDL_Rect rail = {r.x + panel.rail.x, r.y + panel.rail.y, panel.rail.w, panel.rail.h};
		const float part = (UIMotion_value(&panel.at, now) - 1.0f) / (float)(last - 1);
		const int to = (int)lroundf(part * (float)rail.w);
		GpuTexture* track = Gpu_texture(panel.track);
		Gpu_addTinted(track, NULL, &rail, 255, p->progress_track, NULL);
		if (to > 0)
			Gpu_addTinted(track, &(SDL_Rect){0, 0, to, rail.h}, &(SDL_Rect){rail.x, rail.y, to, rail.h}, 255, p->progress_fill, NULL);
		UISprites_add(panel.knob, NULL, (SDL_Rect){rail.x + to - panel.knob->w / 2, middle - panel.knob->h / 2, panel.knob->w, panel.knob->h}, 1.0f, NULL);
	}
	if (UIMotion_isActive(&panel.in, now) || UIMotion_isActive(&panel.at, now))
		UISprites_again();
}

void TimerPanel_open(SDL_Surface* screen) {
	const uint32_t now = UIMotion_now();
	const int pad = DP(DP_EDGE), inner = DP(16), medium = TTF_FontHeight(font.medium);
	const int w = UILayout_width(screen->w - pad * 2, 420);
	drop_panel();
	panel.page_w = screen->w;
	panel.page_h = screen->h;
	panel.number_y = inner + medium + DP(2);
	panel.line_y = panel.number_y + TTF_FontHeight(font.xlarge) + DP(1);
	panel.rail = (SDL_Rect){DP(26), panel.line_y + TTF_FontHeight(font.small) + DP(14), w - DP(52), DP(3)};
	const int h = panel.rail.y + DP(9) + TTF_FontHeight(font.tiny) + DP(6) + UIKit_hintStripHeight() + DP(4);
	panel.rest = (SDL_Rect){(screen->w - w) / 2, screen->h - pad - h, w, h};
	/* what it is set to, or half an hour */
	panel.was_on = SleepTimer_isOn();
	const int left = panel.was_on ? (SleepTimer_seconds(now) + 59) / 60 : 30;
	panel.choice = 1;
	while (panel.choice + 1 < SleepTimer_choices() && SleepTimer_length(panel.choice) < left)
		panel.choice++;
	panel.scrim = UISprites_roundRect(4, 4, 0.0f, 0x000000u, 1.0f);
	panel.track = UISprites_roundRect(panel.rail.w, panel.rail.h, (float)panel.rail.h * 0.5f, 0xFFFFFFu, 1.0f);
	panel.knob = UISprites_knob(DP(11));
	paint_body();
	paint_number();
	paint_line();
	UIMotion_snap(&panel.at, (float)panel.choice);
	UIMotion_snap(&panel.in, 0.0f);
	UIMotion_startLocal(&panel.in, 0.0f, 1.0f, now, UI_MOTION_BASE_MS, UI_EASE_OUT_CUBIC);
	panel.open = panel.body != NULL;
	if (!panel.open) {
		drop_panel();
		return;
	}
	UIPlayerLayers_registerRelease(page_ends);
	UISprites_show(list_panel, UI_SPRITES_SHEET);
	UISprites_present();
}

bool TimerPanel_isOpen(void) {
	/* the button that closed it belongs to it until it is let go */
	return panel.open || UIMotion_now() - panel.closed_at < 40u;
}

static void leave(void) {
	panel.open = false;
	panel.leaves = true;
	panel.closed_at = UIMotion_now();
	UIMotion_startLocal(&panel.in, UIMotion_value(&panel.in, panel.closed_at), 0.0f, panel.closed_at, UI_MOTION_FAST_MS, UI_EASE_IN_OUT_CUBIC);
}

void TimerPanel_handleInput(const char** said) {
	const uint32_t now = UIMotion_now();
	*said = NULL;
	if (!panel.open)
		return;
	const int way = Keys_repeats(KEYS_RIGHT) || Keys_repeats(KEYS_UP) ? 1 : Keys_repeats(KEYS_LEFT) || Keys_repeats(KEYS_DOWN) ? -1
																															   : 0;
	if (way && panel.choice + way >= 1 && panel.choice + way < SleepTimer_choices()) {
		panel.choice += way;
		UIMotion_retargetLocal(&panel.at, (float)panel.choice, now, UI_MOTION_FAST_MS, UI_EASE_OUT_CUBIC);
		paint_number();
		paint_line();
	} else if (Keys_wentDown(KEYS_A)) {
		static char set[96], length[24];
		SleepTimer_choose(panel.choice, now);
		snprintf(set, sizeof(set), T("Sleep timer: %s"), SleepTimer_name(panel.choice, length, sizeof(length)));
		*said = set;
		leave();
	} else if (Keys_wentDown(KEYS_X) && panel.was_on) {
		SleepTimer_choose(0, now);
		*said = "Sleep timer off";
		leave();
	} else if (Keys_wentDown(KEYS_B) || Keys_wentUp(KEYS_MENU)) {
		leave();
	} else {
		const time_t then = time(NULL) + SleepTimer_length(panel.choice) * 60;
		struct tm at;
		if (localtime_r(&then, &at) && at.tm_hour * 60 + at.tm_min != panel.asleep_at)
			paint_line(); /* a minute has passed */
		else
			return;
	}
	UISprites_present();
}
