#include "receive_page.h"

#include <stdio.h>
#include <string.h>

#include "ask.h"
#include "folder.h"
#include "nxlink/receive.h"
#include "nxnet/wifi_power.h"
#include "nxui/app/ui_effects.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_qr.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_sprites.h"

#define LOOK_MS 250					 /* so often it is asked what has come */
#define PATIENCE_MS (10 * 60 * 1000) /* nobody has sent anything for so long: the device may sleep */
#define SPARE ((int64_t)64 << 20)	 /* stays free on the card, for the system and for us */

static struct {
	Receive* receive;
	ReceiveState now;
	uint32_t looked, moved; /* when; `moved`: something has come */
	bool holds, hurries;
	UIPicture still, moving; /* the glass with the code and what to do; how far it is */
	SDL_Rect still_at, moving_at;
} at;

/* ------------------------------------------------------------- what is shown */

/* The white card: the code, and below it the address for whoever has no camera */
static SDL_Rect card_of(void) {
	const int pad = DP(8), below = TTF_FontHeight(font.tiny) + DP(4);
	const int most = at.still_at.h - pad * 2 - below, half = at.still_at.w / 2 - pad;
	const int side = most < half ? most : half;
	return (SDL_Rect){pad, (at.still_at.h - side - below) / 2, side, side + below};
}

static void paint_still(SDL_Surface* s) {
	const SDL_Rect card = card_of();
	const char* address = at.now.address + strlen("http://");
	SDL_Surface* code = UIQr_picture(at.now.address, card.w + card.w / 20); /* on a card a little less than its own white margin is enough */
	UIKit_drawPanel(s, (SDL_Rect){0, 0, s->w, s->h}, DP(12));
	UIKit_fillRoundedRect(s, card, DP(8), SDL_MapRGBA(s->format, 255, 255, 255, 255));
	if (code) { /* only what is dark, or its corners would lie over those of the card */
		(void)SDL_SetColorKey(code, SDL_TRUE, SDL_MapRGBA(code->format, 255, 255, 255, 255));
		(void)SDL_SetSurfaceBlendMode(code, SDL_BLENDMODE_NONE);
		SDL_BlitSurface(code, NULL, s, &(SDL_Rect){card.x + (card.w - code->w) / 2, card.y + (card.w - code->h) / 2, 0, 0});
	}
	SDL_FreeSurface(code);
	int wide = 0;
	Text_measure(font.tiny, address, &wide, NULL);
	const int room = card.w - DP(6);
	(void)UIApp_drawTextFit(s, font.tiny, address, (SDL_Color){30, 30, 36, 255}, card.x + (card.w - (wide < room ? wide : room)) / 2, card.y + card.w - DP(3), room);
}

/* One thing at a time: what to do now, or what comes and how far it is. */
typedef struct {
	char title[300], text[300];
	float part; /* of a file; below 0: none comes */
} Says;

static void say(Says* says) {
	const ReceiveState* now = &at.now;
	const char *title = T("Scan the code with a phone"), *text = T("It has to be on the same Wi-Fi. No app, no cable");
	memset(says, 0, sizeof(*says));
	says->part = -1.0f;
	if (now->coming) {
		const double mb = 1024.0 * 1024.0;
		snprintf(says->title, sizeof(says->title), "%s", now->name);
		snprintf(says->text, sizeof(says->text), T("%.1f of %.1f MB"), (double)now->have / mb, (double)now->size / mb);
		says->part = now->size > 0 ? (float)((double)now->have / (double)now->size) : 0.0f;
		return;
	}
	if (now->full) {
		title = T("The card is full");
		text = "";
	} else if (now->done || now->failed) {
		text = T("Ready for more");
	} else if (now->seen) {
		title = T("Choose songs on the phone");
		text = T("They come here one after the other");
	}
	snprintf(says->title, sizeof(says->title), "%s", title);
	snprintf(says->text, sizeof(says->text), "%s", text);
	if (now->done && !now->full)
		snprintf(says->title, sizeof(says->title), TN(now->done, "%d file has come", "%d files have come"), now->done);
	else if (now->failed && !now->full)
		snprintf(says->title, sizeof(says->title), "%s", T("Nothing has come"));
	if (now->failed && now->done)
		snprintf(says->text, sizeof(says->text), T("%d failed. Ready for more"), now->failed);
	else if (now->failed)
		snprintf(says->text, sizeof(says->text), "%s", T("Only music, lyrics and covers. Ready for more"));
}

static void paint_moving(SDL_Surface* s, const Says* says) {
	const UIKitPalette* p = UIKit_palette();
	const int bar = DP(3);
	int y = UIApp_drawTextLines(s, font.medium, says->title, p->text, 0, 0, s->w, 3, 255) * TTF_FontLineSkip(font.medium) + DP(4);
	if (says->part >= 0.0f) {
		const int wide = (int)((float)s->w * says->part);
		y += DP(4);
		UIEffects_drawTint(s, (SDL_Rect){0, y, s->w, bar}, bar / 2, p->text.r, p->text.g, p->text.b, 60, false);
		UIEffects_drawTint(s, (SDL_Rect){0, y, wide > bar ? wide : bar, bar}, bar / 2, p->text.r, p->text.g, p->text.b, 255, false);
		y += bar + DP(6);
	}
	(void)UIApp_drawTextLines(s, font.small, says->text, p->text2, 0, y, s->w, 4, 255);
}

static void list(void) {
	UISprites_add(at.still.surface, NULL, at.still_at, 1.0f, NULL);
	UISprites_add(at.moving.surface, NULL, at.moving_at, 1.0f, NULL);
}

static void show(SDL_Surface* screen, StatusSign sign) {
	UIApp_beginPage(screen, "Copy Songs by Wi-Fi", sign);
	if (!at.receive || !at.now.address[0]) {
		const bool off = !State_now().wifi_on;
		UIKit_renderEmptyState(screen, !at.receive ? "It does not work now" : off ? "Wi-Fi is off"
																				  : "Wi-Fi is not connected",
							   !at.receive ? "Open this page again" : off ? "Turn it on in the system's settings"
																		  : "This page goes on by itself once it is",
							   NULL);
		UIApp_presentFrame(screen);
		return;
	}
	const int top = UIKit_contentTop(), edge = DP(DP_EDGE), pad = DP(8);
	at.still_at = (SDL_Rect){edge, top, screen->w - edge * 2, screen->h - top - UIKit_hintStripHeight() - DP(8)};
	uint64_t key = UISprites_key(UISprites_key(0x9e3779b9u, at.now.address), UILanguage_code());
	key = key * 0x100000001b3ull ^ (uint64_t)at.still_at.w << 32 ^ (uint64_t)at.still_at.h;
	SDL_Surface* s = UIPicture_begin(&at.still, key, at.still_at.w, at.still_at.h);
	if (s) {
		paint_still(s);
		UIPicture_done(&at.still, key, s);
	}
	Says says;
	const SDL_Rect card = card_of();
	at.moving_at = (SDL_Rect){edge + card.x + card.w + pad * 2, top + card.y + DP(4), at.still_at.w - card.x - card.w - pad * 4, card.h - DP(4)};
	say(&says);
	key = UISprites_key(UISprites_key(0x5bd1e995u, says.title), says.text);
	key = key * 0x100000001b3ull ^ (uint64_t)(int64_t)(says.part * 200.0f) << 8 ^ (uint64_t)at.moving_at.w << 32;
	s = UIPicture_begin(&at.moving, key, at.moving_at.w, at.moving_at.h);
	if (s) {
		paint_moving(s, &says);
		UIPicture_done(&at.moving, key, s);
	}
	UISprites_show(list, UI_SPRITES_CARDS);
	UIKit_renderHintStrip(screen, (char*[]){"B", "BACK", NULL});
	UIApp_presentFrame(screen);
}

/* ------------------------------------------------------------- what comes */

static void hold(bool on) {
	if (on != at.holds)
		Awake_hold(on);
	at.holds = on;
}

static void hurry(bool on) {
	if (on != at.hurries)
		WifiPower_hurry(on);
	at.hurries = on;
}

/* True: the page looks different now */
static bool look(void) {
	const uint32_t ticks = SDL_GetTicks();
	if (!at.receive || ticks - at.looked < LOOK_MS)
		return false;
	at.looked = ticks;
	const ReceiveState now = Receive_state(at.receive), *was = &at.now;
	const bool comes = now.coming != was->coming || now.done != was->done || now.failed != was->failed || now.have != was->have || now.seen != was->seen;
	const bool differs = comes || strcmp(now.address, was->address) != 0 || strcmp(now.name, was->name) != 0;
	at.now = now;
	if (comes)
		at.moved = ticks;
	hold(now.address[0] && (now.coming || ticks - at.moved < PATIENCE_MS));
	hurry(now.coming > 0);
	return differs;
}

PageEnd ReceivePage_run(SDL_Surface* screen, const char* folder, int* came) {
	StatusSign sign = STATUS_NONE;
	PageEnd end = PAGE_BACK;
	bool dirty = true, had_wifi = State_now().wifi_on;
	memset(&at, 0, sizeof(at));
	at.receive = Receive_start(folder, SPARE);
	at.moved = SDL_GetTicks();
	at.looked = at.moved - LOOK_MS;
	(void)look();
	while (1) {
		Keys_poll();
		const PageInput global = Page_input(screen, &sign, 0, NULL, 0, false);
		dirty |= global.dirty;
		if (global.leave) {
			end = PAGE_QUIT;
			break;
		}
		dirty |= look();
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}
		if (Keys_wentDown(KEYS_B)) {
			if (!at.now.coming || Ask_sure(screen, "Stop copying?", "What is coming now is not kept", N_("STOP")))
				break;
			dirty = true;
		}
		Page_tend(&dirty, &sign);
		dirty |= had_wifi != State_now().wifi_on;
		had_wifi = State_now().wifi_on;
		if ((dirty || UIApp_pageTransitionNeedsRender()) && !Dark_is()) {
			dirty = false;
			show(screen, sign);
		}
		Page_wait();
	}
	if (came)
		*came = at.receive ? Receive_state(at.receive).done : 0;
	Receive_stop(at.receive);
	hold(false);
	hurry(false);
	UIPicture_drop(&at.still);
	UIPicture_drop(&at.moving);
	return end;
}
