#include "ui_player.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "net_cover.h"
#include "lyrics.h"
#include "page.h"
#include "player.h"
#include "settings.h"
#include "sleep_timer.h"
#include "spectrum.h"
#include "timer_panel.h"
#include "ui_app_theme.h"
#include "ui_lyrics.h"
#include "ui_playback_visual.h"
#include "ui_sleeve.h"
#include "ui_utils.h"
#include "playback/playback_service.h"
#include "nxui/app/ui_cover.h"
#include "nxui/app/ui_cover_panel.h"
#include "nxui/app/ui_effects.h"
#include "nxui/app/ui_glyphs.h"
#include "nxui/app/ui_host.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_layout.h"
#include "nxui/app/ui_motion.h"
#include "nxui/app/ui_player_layers.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_sprites.h"
#include "nxui/app/ui_text_fit.h"
#include "nxui/app/ui_language.h"
#include "nxnet/net_file.h"
#include "online_song.h"
#include "nxapi/song_name.h"

#define VIEW_MS UI_MOTION_SLOW_MS  /* from the one view to the other */
#define ARRIVE_MS 480u			   /* a song's name comes in */
#define ENTER_MS UI_MOTION_BASE_MS /* the page does */
#define FLIGHT_WAIT_MS 450u		   /* a cover that comes later than that is just there */
#define COVER_WAIT_MS 1500u		   /* a song whose cover is still loading keeps the last one */

/* ------------------------------------------------------------- where everything is */

enum { COVER_VIEW,
	   LYRICS_VIEW,
	   VIEWS };

static struct {
	SDL_Rect page;
	int top; /* height of the strip with the format and the status */
	SDL_Rect cover[VIEWS];
	int column, width; /* everything about the song beside the cover, and as high as that; or under it, see cover_is_over */
	int words_y;	   /* where it begins */
	bool over;
	SDL_Rect wave;	 /* the visualiser, whose line is the timeline there */
	SDL_Rect rail;	 /* the timeline under the lyrics, between the two times */
	int left, right; /* the ends of that row and of the one below it */
	int row[VIEWS];	 /* the middle of what the buttons do, beside the cover of the times too */
	SDL_Rect lyrics; /* and where a line about them goes */
} place;

static UIMotionTween view; /* COVER_VIEW .. LYRICS_VIEW */

static float share(float t, float from, float to) {
	t = (t - from) / (to - from);
	t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f
								   : t;
	return t * t * (3.0f - 2.0f * t);
}

/* ------------------------------------------------------------- what is playing */

/* Of the page as it was rendered last, for the frames in between. */
static struct {
	bool music, elsewhere, words, live;
	float speed, buffer;
	int duration_ms;
	char stream[64], no_words[64];
} shows;

static PlaybackSnapshot playing;
static bool playing_known;

bool PlayerUI_captureVisualSnapshot(void) {
	PlaybackSnapshot now;
	if (!PlaybackService_readInterpolatedSnapshot(PlaybackService_global(), &now)) {
		playing_known = false;
		return false;
	}
	const bool changed = !playing_known || UIPlayback_contentChanged(&playing, &now);
	playing = now;
	playing_known = true;
	return changed;
}

void PlayerUI_clearVisualSnapshot(void) {
	playing_known = false;
}

static bool is_running(void) {
	return playing.state == PLAYBACK_STATE_PLAYING || playing.state == PLAYBACK_STATE_TRANSITIONING ||
		   playing.state == PLAYBACK_STATE_LOADING || playing.state == PLAYBACK_STATE_BUFFERING ||
		   playing.state == PLAYBACK_STATE_SEEKING;
}

static int length_ms(void) {
	return shows.duration_ms > 0 ? shows.duration_ms : playing.duration_ms;
}

static float song_progress(void) {
	const float t = length_ms() > 0 ? (float)playing.position_ms / (float)length_ms() : 0.0f;
	return fminf(fmaxf(t, 0.0f), 1.0f);
}

/* ------------------------------------------------------------- the song's name */

enum { TITLE,
	   TITLE_REST,
	   ARTIST,
	   ALBUM,
	   WORDS };

/* The words of one view. The title takes two rows where there is room for them. */
typedef struct {
	UIPicture words[WORDS];
	SDL_Rect at[WORDS];	   /* `w` is the room there is; a title may be longer and runs through it */
	uint32_t since[WORDS]; /* one of them alone says something else: it comes in */
} Heading;

static Heading headings[VIEWS];
static Heading heading_before; /* of the last song, on its way out */
static UIMotionTween arrive;   /* 0 = the last song's, 1 = this one's */
static int arrive_from = 1;	   /* from the right, or -1: the song before this one comes from the left, as the record turns back */
static bool arrive_beside;	   /* else from below, with the page */
static uint32_t run_from;	   /* the long title has stood still since */

#define RUN_WAIT_MS 1800u
#define RUN_SPEED 0.045f /* pixels a millisecond, at scale 1 */
#define RUN_ROUNDS 2
#define WORD_MS UI_MOTION_BASE_MS

static void drop_heading(Heading* h) {
	for (int w = 0; w < WORDS; w++)
		UIPicture_drop(&h->words[w]);
}

static TTF_Font* word_font(int word) {
	const bool large = place.page.w > 1024;
	return word == ARTIST ? (large ? font.medium : font.small) : word == ALBUM ? (large ? font.small : font.tiny)
															 : large		   ? font.title
																			   : font.large;
}

static int word_height(int word) {
	return TTF_FontHeight(word_font(word));
}

/* As much of the title as goes on the first row, broken between two words; what is left
 * in `rest`. Newlines in a tag are no rows of their own. */
static void break_title(const char* title, int room, char* first, char* rest, size_t size) {
	char text[PLAYBACK_TITLE_MAX];
	snprintf(text, sizeof(text), "%s", title);
	for (char* p = text; *p; p++)
		if (*p == '\n' || *p == '\r' || *p == '\t')
			*p = ' ';
	snprintf(first, size, "%s", text);
	if (!rest)
		return;
	rest[0] = '\0';
	char fitted[PLAYBACK_TITLE_MAX + 4];
	size_t split = UITextFit_prefix(word_font(TITLE), text, room, "", fitted, sizeof(fitted));
	if (split == 0 || split >= strlen(text))
		return;
	/* a long word breaks where the row ends */
	const size_t between = UITextFit_break(text, split);
	split = between > split / 2 ? between : split;
	first[split] = '\0';
	while (split > 0 && first[split - 1] == ' ')
		first[--split] = '\0';
	snprintf(rest, size, "%s", text + split + strspn(text + split, " "));
}

/* One that is too long `runs`, or ends in dots. */
static bool set_word(Heading* h, int word, const char* text, int x, int y, int room, bool runs) {
	const UIKitPalette* p = UIKit_palette();
	char fitted[PLAYBACK_TITLE_MAX + 4];
	if (runs)
		snprintf(fitted, sizeof(fitted), "%s", text);
	else
		UITextFit_copy(word_font(word), text, room, fitted, sizeof(fitted));
	h->at[word] = (SDL_Rect){x, y, room, word_height(word)};
	const uint64_t key = UISprites_key((uint64_t)word + 1, fitted);
	if (fitted[0] ? UIPicture_shows(&h->words[word], key) : !h->words[word].surface)
		return false;
	const uint32_t now = UIMotion_now();
	h->since[word] = now ? now : 1;
	UIPicture_set(&h->words[word], key, UISprites_text(word_font(word), fitted, word == ARTIST ? p->text2 : word == ALBUM ? p->text3
																														  : p->text));
	return true;
}

/* Some lines over a lower visualiser: a podcast says what it is about. */
static UIPicture about_text;
static int about_height;
static SDL_Rect about_at;

static void set_about(const char* text, int room, int lines) {
	const int line = TTF_FontHeight(font.tiny);
	const uint64_t key = UISprites_key((uint64_t)room << 8 | (uint64_t)(lines & 255), text);
	if (!text[0] || lines < 1) {
		UIPicture_drop(&about_text);
		about_height = 0;
		return;
	}
	SDL_Surface* s = UIPicture_begin(&about_text, key, room, line * lines);
	if (!s)
		return;
	about_height = line * UIApp_drawTextLines(s, font.tiny, text, UIKit_palette()->text2, 0, 0, room, lines, 255);
	UIPicture_done(&about_text, key, s);
}

/* The rows of a view. True when one of them says something else now. */
static bool set_heading(Heading* h, int view, const PlayerPage* page) {
	const SDL_Rect cover = place.cover[view];
	const char* title = page->title ? page->title : playing.title;
	const char* artist = page->text ? page->text : playing.secondary_title;
	const char* album = page->detail ? page->detail : page->title ? ""
																  : playing.album;
	title = title[0] ? title : T("Unknown title");
	artist = artist[0] || page->text ? artist : T("Unknown artist");
	char first[PLAYBACK_TITLE_MAX], rest[PLAYBACK_TITLE_MAX] = "";
	const bool beside = view == COVER_VIEW;
	const int x = beside ? place.column : cover.x + cover.w + DP(10);
	const int room = beside ? place.width : place.page.w - x - DP(DP_EDGE);
	int y = beside ? place.words_y : cover.y;
	break_title(title, room, first, beside && !place.over ? rest : NULL, sizeof(first)); /* across the page one row is enough */
	const int row = word_height(TITLE) + DP(1), rows = rest[0] ? 2 : 1;
	bool changed = set_word(h, TITLE, first, x, y, room, true);
	changed |= set_word(h, TITLE_REST, rest, x, y + row, room, true);
	y += rows * row + (view == COVER_VIEW ? DP(2) : 0);
	/* one line at a time is enough to move */
	const UIPicture* title_end = &h->words[rest[0] ? TITLE_REST : TITLE];
	changed |= set_word(h, ARTIST, artist, x, y, room, !title_end->surface || title_end->surface->w <= room);
	y += word_height(ARTIST);
	changed |= set_word(h, ALBUM, beside ? album : "", x, y + DP(1), room, false);
	if (!beside)
		return changed;
	if (page->about) {
		y += DP(5) + (album[0] ? DP(1) + word_height(ALBUM) : 0);
		set_about(page->about, room, (place.wave.y - y) / TTF_FontHeight(font.tiny));
		about_at = (SDL_Rect){x, y, room, about_height};
	}
	return changed;
}

/* A title longer than its room runs through it twice and rests. */
static bool list_running(SDL_Surface* text, SDL_Rect at, float strength, uint32_t now) {
	const int round = text->w + DP(30), over = text->w > at.w;
	const uint32_t since = now - run_from;
	const float run = since > RUN_WAIT_MS ? (float)(since - RUN_WAIT_MS) * RUN_SPEED * (float)DP(1) : 0.0f;
	const bool waits = over && !UIHost_reducedMotion() && since <= RUN_WAIT_MS; /* no frames for that */
	const bool runs = over && !UIHost_reducedMotion() && !waits && run < (float)(round * RUN_ROUNDS);
	if (waits)
		UISprites_againAt(run_from + RUN_WAIT_MS + 1);
	const int from = runs ? (int)run % round : 0;
	for (int x = -from; x < at.w; x += round) {
		const int left = x < 0 ? -x : 0, w = text->w - left < at.w - (x + left) ? text->w - left : at.w - (x + left);
		if (w > 0)
			UISprites_add(text, &(SDL_Rect){left, 0, w, text->h}, (SDL_Rect){at.x + x + left, at.y, w, text->h},
						  strength, NULL);
		if (!runs)
			break;
	}
	return runs;
}

static bool list_word(const Heading* h, int word, SDL_Rect at, float strength, uint32_t now) {
	static const float delay[WORDS] = {0.0f, 0.05f, 0.12f, 0.24f};
	SDL_Surface* text = h->words[word].surface;
	if (!text || strength <= 0.0f)
		return false;
	/* one row after the other rises into its place, when the last song's have gone */
	const float from = delay[word] + (heading_before.words[TITLE].surface ? 0.35f : 0.0f);
	const float in = fmaxf(0.0f, (UIMotion_value(&arrive, now) - from) / (1.0f - from));
	const int way = (int)lroundf((1.0f - in) * (float)DP(arrive_beside ? 26 : 12));
	if (arrive_beside)
		at.x += arrive_from * way;
	else
		at.y += way;
	const uint32_t age = now - h->since[word];
	const float fresh = age < WORD_MS ? (float)age / (float)WORD_MS : 1.0f;
	return list_running(text, at, strength * fminf(in, fresh), now) || fresh < 1.0f;
}

static bool list_headings(float v, uint32_t now) {
	const Heading *a = &headings[COVER_VIEW], *b = &headings[LYRICS_VIEW];
	bool runs = false;
	for (int w = 0; w < WORDS; w++) {
		const SDL_Surface *in_a = a->words[w].surface, *in_b = b->words[w].surface;
		if (in_a && in_b) {
			/* it goes over to its other place; where it says more there, it changes on the way */
			const SDL_Rect at = UICoverFlight_between(a->at[w], b->at[w], v);
			const bool same = a->words[w].key == b->words[w].key;
			runs |= list_word(a, w, at, same ? 1.0f : 1.0f - share(v, 0.0f, 0.5f), now);
			if (!same)
				runs |= list_word(b, w, at, share(v, 0.5f, 1.0f), now);
		} else {
			runs |= list_word(a, w, a->at[w], 1.0f - share(v, 0.0f, 0.4f), now);
			runs |= list_word(b, w, b->at[w], share(v, 0.6f, 1.0f), now);
		}
	}
	const float gone = UIMotion_value(&arrive, now);
	for (int w = 0; w < WORDS; w++)
		if (heading_before.words[w].surface) {
			SDL_Rect at = heading_before.at[w];
			at.x -= arrive_from * (int)lroundf(gone * (float)DP(26));
			SDL_Surface* text = heading_before.words[w].surface;
			const int shown = text->w < at.w ? text->w : at.w;
			UISprites_add(text, &(SDL_Rect){0, 0, shown, text->h}, (SDL_Rect){at.x, at.y, shown, text->h},
						  1.0f - share(gone, 0.0f, 0.4f), NULL);
		}
	if (gone >= 1.0f)
		drop_heading(&heading_before);
	return runs;
}

/* ------------------------------------------------------------- the strip and the buttons */

static UIPicture top_strip, controls;
static UIPicture around[2]; /* the names before and after this one */

/* What is in the file: "24/96kHz", and of one that has left something out "44.1kHz". How the device makes it heard is
 * another thing: a DAC's page says both. */
static void say_quality(AudioFormat format, char* out, size_t size) {
	const bool known = playing.source_sample_rate > 0;
	const double khz = (known ? playing.source_sample_rate : playing.output_sample_rate) / 1000.0;
	if (known && AudioFormat_isLossless(format) && playing.source_bits_per_sample > 0)
		snprintf(out, size, "%d/%.4gkHz", playing.source_bits_per_sample, khz);
	else
		snprintf(out, size, "%.4gkHz", khz);
}

/* While the sleep timer is on: a moon and what is left, beside the device's own signs. */
static UIPicture timer_badge;
static int timer_right;
static int timer_shown; /* its seconds */

static int timer_width(void) {
	int w = 0;
	if (!SleepTimer_isOn())
		return 0;
	Text_measure(font.tiny, SleepTimer_seconds(UIMotion_now()) >= 3600 ? "0:00:00" : "00:00", &w, NULL);
	return w + DP(8 + 3 + 10);
}

/* True: it says something else than before. */
static bool paint_timer(void) {
	const int seconds = SleepTimer_seconds(UIMotion_now()), w = timer_width(), h = TTF_FontHeight(font.tiny) + DP(4), moon = DP(8);
	const UIKitPalette* p = UIKit_palette();
	char left[16];
	if (seconds == timer_shown && (timer_badge.surface != NULL) == (seconds > 0))
		return false;
	timer_shown = seconds;
	if (!seconds) {
		UIPicture_drop(&timer_badge);
		return true;
	}
	if (seconds >= 3600)
		snprintf(left, sizeof(left), "%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
	else
		snprintf(left, sizeof(left), "%02d:%02d", seconds / 60, seconds % 60);
	const uint64_t key = UISprites_key(1, left);
	SDL_Surface* s = UIPicture_begin(&timer_badge, key, w, h);
	if (!s)
		return false;
	UIEffects_drawTint(s, (SDL_Rect){0, 0, w, h}, h / 2, p->tint[0], p->tint[1], p->tint[2], p->chip_alpha, false);
	TimerPanel_drawMoon(s, DP(5), (h - moon) / 2, moon, p->text);
	UIApp_drawTextFit(s, font.tiny, left, p->text, DP(5) + moon + DP(3), DP(2), w);
	UIPicture_done(&timer_badge, key, s);
	return true;
}

/* What it is, which one of how many, and the device's status. The status changes by
 * itself, so this is painted every time; only rows that differ go to the GPU. */
static void paint_top(StatusSign show_setting, const PlayerPage* page) {
	SDL_Surface* s = UISprites_beginPicture(place.page.w, place.top);
	if (!s)
		return;
	const bool online = OnlineSong_is(playing.uri);
	const AudioFormat kind = page->kind || online	 ? AUDIO_FORMAT_UNKNOWN
							 : playing.source_format ? playing.source_format
													 : Player_detectFormat(playing.uri[0] ? playing.uri : playing.stable_id);
	const char* format = page->kind ? T(page->kind) : online ? (NetFile_waits() ? T("LOADING") : T("STREAMING"))
															 : get_format_name(kind);
	char of[32] = "", phone[96], both[160];
	if (page->count > 0)
		snprintf(of, sizeof(of), "%02d / %02d", page->number, page->count);
	int signs;
	const bool has_app = page->elsewhere && page->from && page->from[0];
	if (page->elsewhere) { /* a phone may be called anything: its app and the numbers keep their room */
		UITextFit_copy(font.tiny, format, DP(72), phone, sizeof(phone));
		format = phone;
	}
	if (playing.output_route == PLAYBACK_ROUTE_USB_DAC) {
		snprintf(both, sizeof(both), "%s%s%s", format, has_app ? UIKit_META_SEP : "", has_app ? page->from : "");
		signs = UIApp_drawDacHeader(s, both, of, &playing, show_setting, place.top, timer_width());
	} else {
		const int y = DP(DP_EDGE);
		int x = DP(DP_EDGE);
		char second[24] = "";
		x += UIKit_drawBadge(s, format, x, y);
		if (has_app)
			x += DP(4) + UIKit_drawBadge(s, page->from, x + DP(4), y);
		if (page->elsewhere && playing.output_sample_rate > 0)
			snprintf(second, sizeof(second), "%d/%.4gkHz", playing.output_significant_bits, playing.output_sample_rate / 1000.0);
		else if (page->live)
			snprintf(second, sizeof(second), "%s", playing.state == PLAYBACK_STATE_PLAYING ? T("LIVE") : "");
		else if (!page->kind && playing.output_sample_rate > 0)
			say_quality(kind, second, sizeof(second));
		if (second[0])
			x += DP(4) + UIKit_drawBadge(s, second, x + DP(4), y);
		if (of[0])
			UIApp_drawTextFit(s, font.tiny, of, UIKit_palette()->text2, x + DP(8), y + DP(2), DP(80));
		signs = Status_paint(s, show_setting);
	}
	UISprites_endPicture(s);
	UISprites_updatePicture(&top_strip.surface, s);
	timer_right = place.page.w - DP(DP_EDGE) - signs - DP(6);
	(void)paint_timer();
}

static void paint_mode(SDL_Surface* s, UIGlyph glyph, SDL_Rect r, bool on) {
	const UIKitPalette* p = UIKit_palette();
	const int ring = DP(3), dot = DP(2);
	if (on)
		UIEffects_drawTint(s, (SDL_Rect){r.x - ring, r.y - ring, r.w + ring * 2, r.h + ring * 2},
						   r.h / 2 + ring, 255, 255, 255, 22, false);
	UIGlyphs_draw(s, glyph, r, on ? p->text : p->text3);
	if (on)
		UIEffects_drawTint(s, (SDL_Rect){r.x + (r.w - dot) / 2, r.y + r.h + DP(2), dot, dot}, dot / 2,
						   242, 244, 248, 255, false);
}

static void format_speed(char* out, size_t size, float speed) {
	snprintf(out, size, "%.4g\xC3\x97", speed);
}

/* What a press of A does now. */
static UIGlyph state_glyph(void) {
	return !is_running() ? UI_GLYPH_PLAY : shows.live ? UI_GLYPH_STOP
													  : UI_GLYPH_PAUSE;
}

/* Under the middle of the timeline: whether it plays, and what else the buttons have set. */
static void paint_controls(const PlayerPage* page) {
	const int icon = DP(12), gap = DP(15), side = DP(5), h = DP(24), y = (h - icon) / 2;
	char state[48], speed[16];
	int w = icon, speed_w = 0, speed_h = 0;
	const bool modes = page->music && !page->elsewhere;
	format_speed(speed, sizeof(speed), page->speed);
	if (modes) {
		w = icon * 3 + gap * 2;
	} else if (page->speed > 0.0f) {
		Text_measure(font.tiny, speed, &speed_w, &speed_h);
		speed_w += DP(12);
		w = icon + gap + speed_w;
	}
	snprintf(state, sizeof(state), "%d %d %d %d %d %s", w, state_glyph(), modes, page->shuffle, page->repeat, speed);
	const uint64_t key = UISprites_key(1, state);
	SDL_Surface* s = UIPicture_begin(&controls, key, w + side * 2, h);
	if (!s)
		return;
	int x = side;
	if (modes) {
		paint_mode(s, UI_GLYPH_SHUFFLE, (SDL_Rect){x, y, icon, icon}, page->shuffle);
		x += icon + gap;
	}
	UIGlyphs_draw(s, state_glyph(), (SDL_Rect){x, y, icon, icon}, UIKit_palette()->text);
	x += icon + gap;
	if (modes) {
		paint_mode(s, UI_GLYPH_REPEAT, (SDL_Rect){x, y, icon, icon}, page->repeat);
	} else if (page->speed > 0.0f) {
		const bool normal = fabsf(page->speed - 1.0f) < 0.01f;
		const SDL_Rect chip = {x, (h - speed_h) / 2 - DP(1), speed_w, speed_h + DP(2)};
		UIEffects_drawTint(s, chip, chip.h / 2, 255, 255, 255, normal ? 26 : 235, false);
		UIApp_drawTextFit(s, font.tiny, speed, normal ? UIKit_palette()->text2 : (SDL_Color){18, 18, 22, 255},
						  chip.x + DP(6), (h - speed_h) / 2, speed_w);
	}
	UIPicture_done(&controls, key, s);
}

/* What is before and after this one, in the two lower corners of the page: the same place
 * in both views. The arrows are at the outside. */
static void paint_around(const char* previous, const char* next) {
	const int icon = DP(8), gap = DP(5), h = TTF_FontHeight(font.tiny);
	/* the buttons are between them in the one view */
	const int room = (place.right - place.left - (controls.surface ? controls.surface->w : 0)) / 2 - DP(8);
	for (int i = 0; i < 2; i++) {
		UIPicture* p = &around[i];
		char fitted[256];
		int w = 0;
		UITextFit_copy(font.tiny, i ? (next ? next : "") : previous ? previous
																	: "",
					   room - icon - gap, fitted, sizeof(fitted));
		if (!fitted[0]) {
			UIPicture_drop(p);
			continue;
		}
		Text_measure(font.tiny, fitted, &w, NULL);
		SDL_Surface* s = UIPicture_begin(p, UISprites_key(i + 1, fitted), w + 1 + gap + icon, h);
		if (!s)
			continue;
		const SDL_Color color = UIKit_palette()->text2;
		UIGlyphs_draw(s, i ? UI_GLYPH_NEXT : UI_GLYPH_PREVIOUS, (SDL_Rect){i ? w + 1 + gap : 0, (h - icon) / 2, icon, icon}, color);
		UIApp_drawTextFit(s, font.tiny, fitted, color, i ? 0 : icon + gap, 0, w + 1);
		UIPicture_done(p, UISprites_key(i + 1, fitted), s);
	}
}

static PlayerButton last_skip; /* for the way the record turns */
static uint32_t last_skip_at;
static UIMotionTween skipping; /* from 0 to 1: that button was pressed */

static void list_around(float strength, uint32_t now) {
	const float push = sinf(UIMotion_value(&skipping, now) * 3.14159f);
	for (int i = 0; i < 2; i++) {
		SDL_Surface* s = around[i].surface;
		const float mine = last_skip == (i ? PLAYER_BUTTON_NEXT : PLAYER_BUTTON_PREVIOUS) ? push : 0.0f;
		const int aside = (int)lroundf(mine * (float)DP(4)); /* the way it goes */
		if (s)
			UISprites_add(s, NULL, (SDL_Rect){(i ? place.right - s->w : place.left) + (i ? aside : -aside), place.row[LYRICS_VIEW] - s->h / 2, s->w, s->h},
						  strength * (0.85f + 0.15f * mine), NULL);
	}
}

/* ------------------------------------------------------------- the timeline */

/* The line and what has played of it are pictures the GPU stretches; only the two times
 * are painted, once a second. Beside the cover the visualiser is the timeline: there is a
 * line when that is switched off, and in the view with the words, between the two times. */
static UIPicture time_played, time_whole;
static SDL_Surface* line_picture;
static UIMotionTween enter; /* of the whole page */
static UIMotionTween grip;	/* 1 while the user moves it */
static uint32_t grip_since;
static struct {
	int x, second;
} time_shown;

static void time_text(char* out, size_t size, int ms) {
	const int s = ms > 0 ? ms / 1000 : 0;
	if (s >= 3600)
		snprintf(out, size, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
	else
		snprintf(out, size, "%02d:%02d", s / 60, s % 60);
}

static void paint_time(UIPicture* p, const char* text, SDL_Color color) {
	const uint64_t key = UISprites_key(1, text);
	if (!UIPicture_shows(p, key))
		UIPicture_set(p, key, UISprites_text(font.tiny, text, color));
}

/* What the visualiser's shape stands on; another shape has it elsewhere. */
static UIMotionTween line_y;

static SDL_Rect rail_at(uint32_t now) {
	const int y = (int)lroundf(UIMotion_value(&line_y, now)) - place.rail.h / 2;
	return UICoverFlight_between((SDL_Rect){place.wave.x, y, place.wave.w, place.rail.h}, place.rail,
								 UIMotion_value(&view, now));
}

static int played_to(SDL_Rect rail) {
	return rail.x + (int)lroundf((float)rail.w * song_progress());
}

static bool timeline_has_moved(void) {
	return !shows.live && (played_to(rail_at(UIMotion_now())) != time_shown.x ||
						   playing.position_ms / 1000 != time_shown.second);
}

/* With round ends, and as long as it has to be: the picture has the ends and a little of
 * what is between them. */
static void list_line(SDL_Rect r, SDL_Color c, float strength) {
	const int end = DP(1), h = place.rail.h;
	if (!line_picture)
		line_picture = UISprites_roundRect(end * 2 + 4, h, (float)h * 0.5f, 0xFFFFFFu, 1.0f);
	if (!line_picture || r.w <= 0)
		return;
	GpuTexture* line = Gpu_texture(line_picture);
	const Uint8 alpha = (Uint8)(255.0f * strength + 0.5f);
	if (r.w <= end * 2) {
		Gpu_addTinted(line, NULL, &r, alpha, c, NULL);
		return;
	}
	const SDL_Rect from[] = {{0, 0, end, h}, {end + 1, 0, 2, h}, {end + 4, 0, end, h}};
	const SDL_Rect to[] = {{r.x, r.y, end, r.h}, {r.x + end, r.y, r.w - end * 2, r.h}, {r.x + r.w - end, r.y, end, r.h}};
	for (int i = 0; i < 3; i++)
		Gpu_addTinted(line, &from[i], &to[i], alpha, c, NULL);
}

static const SDL_Color white = {248, 249, 250, 255};

static void list_centred(SDL_Surface* s, int x, int middle, float strength) {
	if (s)
		UISprites_add(s, NULL, (SDL_Rect){x, middle - s->h / 2, s->w, s->h}, strength, NULL);
}

/* The visualiser's colour is the timeline's too; another song's comes in with it. */
static SDL_Color accent_now(uint32_t now) {
	static SDL_Color from, to;
	static UIMotionTween turn;
	const SDL_Color goal = Spectrum_accent();
	const float t = UIMotion_value(&turn, now);
	const SDL_Color c = {(Uint8)(from.r + (to.r - from.r) * t), (Uint8)(from.g + (to.g - from.g) * t),
						 (Uint8)(from.b + (to.b - from.b) * t), 255};
	if (memcmp(&goal, &to, sizeof(goal)) != 0) {
		from = c;
		to = goal;
		UIMotion_startLocal(&turn, 0.0f, 1.0f, now, UI_MOTION_SLOW_MS * 2, UI_EASE_OUT_CUBIC);
	}
	if (UIMotion_isActive(&turn, now))
		UISprites_again();
	return c;
}

/* A stream has no end: what it is, and how much of it is waiting to be heard. */
static UIMotionTween buffer_shown;

static void list_stream(SDL_Rect rail, int row, uint32_t now, float in) {
	const int w = DP(36), x = rail.x + rail.w - w;
	paint_time(&time_played, shows.stream, UIKit_palette()->text2);
	list_centred(controls.surface, rail.x - DP(5), row, in);
	list_centred(time_played.surface, rail.x + DP(12 + 8), row, in);
	UIMotion_retargetLocal(&buffer_shown, fminf(1.0f, fmaxf(0.0f, shows.buffer)), now, UI_MOTION_SLOW_MS,
						   UI_EASE_OUT_CUBIC);
	list_line((SDL_Rect){x, row - rail.h / 2, w, rail.h}, white, 0.22f * in);
	list_line((SDL_Rect){x, row - rail.h / 2, (int)lroundf((float)w * UIMotion_value(&buffer_shown, now)), rail.h},
			  accent_now(now), in);
	if (UIMotion_isActive(&buffer_shown, now))
		UISprites_again();
}

static void list_timeline(void) {
	const uint32_t now = UIMotion_now();
	const UIKitPalette* p = UIKit_palette();
	const SDL_Rect rail = rail_at(now);
	const float v = UIMotion_value(&view, now), in = UIMotion_value(&enter, now);
	const int row = place.row[COVER_VIEW] + (int)lroundf((float)(place.row[LYRICS_VIEW] - place.row[COVER_VIEW]) * v);
	/* on the way to the words the visualiser turns into a line */
	const float drawn = Spectrum_isVisible() ? share(v, 0.0f, 0.4f) * in : in;
	if (shows.live) {
		Spectrum_setPlayhead(-1);
		list_line(rail, white, 0.22f * drawn);
		list_stream(rail, row, now, in);
		return;
	}
	if (grip_since && now - grip_since > 400u) {
		grip_since = 0;
		UIMotion_retargetLocal(&grip, 0.0f, now, UI_MOTION_FAST_MS, UI_EASE_OUT_CUBIC);
	}
	const int length = length_ms();
	char text[20] = "--:--";
	time_text(text, sizeof(text), playing.position_ms);
	paint_time(&time_played, text, p->text2);
	snprintf(text, sizeof(text), "%s", shows.speed > 0.0f ? "-" : "");
	if (length > 0 && shows.speed > 0.0f) /* the two times change with the same tick */
		time_text(text + 1, sizeof(text) - 1, (length / 1000 - playing.position_ms / 1000) * 1000);
	else if (length > 0)
		time_text(text, sizeof(text), length);
	paint_time(&time_whole, length > 0 ? text : "--:--", p->text3);

	/* it grows under the finger */
	const float held = UIMotion_value(&grip, now);
	const int tall = rail.h + (int)lroundf(held * (float)DP(1)), x = played_to(rail);
	const SDL_Rect line = {rail.x, rail.y + (rail.h - tall) / 2, rail.w, tall};
	Spectrum_setPlayhead(x);
	list_line(line, white, 0.22f * drawn);
	list_line((SDL_Rect){line.x, line.y, x - line.x, line.h}, accent_now(now), drawn);
	/* under the visualiser's ends, or at the ends of the line */
	const int beside = place.rail.y + place.rail.h / 2;
	const int from = place.wave.x + (int)lroundf((float)(place.left - place.wave.x) * v);
	const int to = place.wave.x + place.wave.w + (int)lroundf((float)(place.right - place.wave.x - place.wave.w) * v);
	const int times = place.row[COVER_VIEW] + (int)lroundf((float)(beside - place.row[COVER_VIEW]) * v);
	list_centred(time_played.surface, from, times, in);
	list_centred(time_whole.surface, to - (time_whole.surface ? time_whole.surface->w : 0), times, in);
	list_centred(controls.surface, (from + to - (controls.surface ? controls.surface->w : 0)) / 2, row, in);
	time_shown.x = x;
	time_shown.second = playing.position_ms / 1000;
	if (grip_since || UIMotion_isActive(&grip, now) || UIMotion_isActive(&line_y, now))
		UISprites_again();
}

/* ------------------------------------------------------------- a word about a button */

#define HUD_MS 650u
#define NOTICE_MS 1300u /* about a button that was just pressed; */
#define NEWS_MS 3000u	/* and about anything else */
#define NOTE_FADE_MS 140u

static UIPicture hud, notice;
static PlayerButton hud_button;
static UIGlyph hud_glyph;
static uint32_t hud_since, notice_since;
static char notice_text[96];
static uint32_t notice_ms;
static bool page_open;
static int browsed = -1; /* line of the lyrics */

void PlayerUI_pressed(PlayerButton button) {
	const uint32_t now = UIMotion_now();
	if (button == PLAYER_BUTTON_SEEK) {
		grip_since = now ? now : 1;
		UIMotion_retargetLocal(&grip, 1.0f, now, UI_MOTION_FAST_MS, UI_EASE_OUT_CUBIC);
	} else if (button == PLAYER_BUTTON_PLAY) {
		/* what it leads to, which is known before it has happened */
		hud_glyph = state_glyph();
		hud_button = button;
		hud_since = now;
	} else if (button != PLAYER_BUTTON_NONE) { /* the names at the foot answer, and then the song's own comes from that side */
		hud_button = PLAYER_BUTTON_NONE;
		last_skip = button;
		last_skip_at = now;
		UIMotion_startLocal(&skipping, 0.0f, 1.0f, now, UI_MOTION_BASE_MS, UI_EASE_OUT_CUBIC);
	}
}

static void show_notice(const char* text, uint32_t ms) {
	if (!text || !text[0])
		return;
	/* one that is there already only says something else */
	const uint32_t now = UIMotion_now();
	const bool there = notice_text[0] && now - notice_since < notice_ms - NOTE_FADE_MS;
	snprintf(notice_text, sizeof(notice_text), "%s", T(text));
	notice_since = there ? now - NOTE_FADE_MS : now;
	notice_ms = ms;
}

void PlayerUI_showNotice(const char* text) {
	show_notice(text, NOTICE_MS);
}

bool PlayerUI_tell(const char* text) {
	if (page_open)
		show_notice(text, NEWS_MS);
	return page_open;
}

void PlayerUI_showSeekFeedback(int delta_ms, int target_ms) {
	char text[96], at[16];
	time_text(at, sizeof(at), target_ms);
	snprintf(text, sizeof(text), "%+ds" UIKit_META_SEP "%s", delta_ms / 1000, at);
	PlayerUI_showNotice(text);
}

void PlayerUI_nextVisualizer(void) {
	Spectrum_cycleTypeNoPresent();
	PlayerUI_showNotice(Spectrum_isVisible() ? Spectrum_getTypeName() : "Only the timeline");
}

void PlayerUI_clearFeedback(void) {
	hud_button = PLAYER_BUTTON_NONE;
	notice_text[0] = '\0';
	grip_since = 0;
	UIMotion_snap(&grip, 0.0f);
}

/* In and out at the ends of its time. */
static float note_strength(uint32_t age, uint32_t length) {
	const float in = (float)age / (float)NOTE_FADE_MS, out = (float)(length - age) / (float)NOTE_FADE_MS;
	return age >= length ? 0.0f : fminf(1.0f, fminf(in, out));
}

/* Over the cover, large or small, for the middle of the page belongs to what moves. */
static bool list_hud(SDL_Rect over, uint32_t now) {
	const uint32_t age = now - hud_since;
	if (hud_button == PLAYER_BUTTON_NONE)
		return false;
	if (age >= HUD_MS || over.w <= 0 || view.to > 0.5f) { /* the small cover beside the words would be gone under it */
		hud_button = PLAYER_BUTTON_NONE;
		return false;
	}
	const int whole = place.cover[COVER_VIEW].w * 88 / 100 < place.page.h / 4 ? place.cover[COVER_VIEW].w * 88 / 100 : place.page.h / 4;
	const uint64_t key = (uint64_t)hud_glyph + 1;
	SDL_Surface* s = UIPicture_begin(&hud, key, whole, whole);
	if (s) {
		const SDL_Rect box = {0, 0, whole, whole};
		UIEffects_drawTint(s, box, whole / 4, 10, 10, 14, 170, false);
		UIEffects_drawAcrylic(s, box, whole / 4, 16);
		UIGlyphs_draw(s, hud_glyph, (SDL_Rect){whole / 4, whole / 4, whole / 2, whole / 2}, UIKit_palette()->text);
		UIPicture_done(&hud, key, s);
	}
	/* pressed in, it springs back */
	const float pop = UIHost_reducedMotion() ? 1.0f : 0.86f + 0.14f * UIMotion_ease(UI_EASE_OUT_BACK, (float)age / (float)UI_MOTION_BASE_MS);
	const float most = (float)(over.w * 88 / 100);
	const int size = (int)lroundf(((float)whole < most ? (float)whole : most) * pop);
	const float out = (float)(HUD_MS - age) / (float)NOTE_FADE_MS;
	UISprites_add(hud.surface, NULL, (SDL_Rect){over.x + (over.w - size) / 2, over.y + (over.h - size) / 2, size, size},
				  fminf(1.0f, out), NULL);
	return true;
}

static bool list_notice(uint32_t now) {
	char text[96] = "";
	float strength = 0.0f;
	LyricLine line;
	if (notice_text[0]) {
		strength = note_strength(now - notice_since, notice_ms);
		if (now - notice_since >= notice_ms)
			notice_text[0] = '\0';
		snprintf(text, sizeof(text), "%s", notice_text);
	}
	const bool passing = text[0] != '\0';
	if (!passing && browsed >= 0) {
		strength = 1.0f;
		if (Lyrics_getState() == LYRICS_TIMED && Lyrics_getLine(browsed, &line))
			snprintf(text, sizeof(text), T("A  Play from %d:%02d   \xC2\xB7   B  Follow"), line.start_ms / 60000,
					 line.start_ms / 1000 % 60);
		else /* a guessed time is no place to jump to */
			snprintf(text, sizeof(text), "%s", T("B  Follow the song"));
	}
	if (!text[0])
		return false;
	const uint64_t key = UISprites_key(1, text);
	int w = 0, h = 0;
	Text_measure(font.tiny, text, &w, &h);
	const int room = place.page.w - DP(DP_EDGE) * 2 - DP(16);
	w = (w < room ? w : room) + DP(16);
	h += DP(8);
	SDL_Surface* s = UIPicture_begin(&notice, key, w, h);
	if (s) {
		UIEffects_drawTint(s, (SDL_Rect){0, 0, w, h}, h / 2, 12, 14, 20, 225, true);
		UIApp_drawTextFit(s, font.tiny, text, UIKit_palette()->text, DP(8), DP(4), w - DP(16) + 1);
		UIPicture_done(&notice, key, s);
	}
	if (notice.surface) {
		const int low = place.page.h - DP(DP_EDGE), over = place.rail.y - DP(6);
		const int foot = low + (int)lroundf((float)(over - low) * UIMotion_value(&view, now));
		UISprites_add(notice.surface, NULL, (SDL_Rect){(place.page.w - notice.surface->w) / 2, foot - notice.surface->h, notice.surface->w, notice.surface->h}, strength, NULL);
	}
	return passing;
}

/* ------------------------------------------------------------- lyrics */

#define SEARCH_SAY_MS 500u /* a file on the card is found long before that */

static UIPicture no_lyrics;
static uint32_t search_since;

bool PlayerUI_browseLyrics(int step) {
	const int count = Lyrics_getLineCount();
	if (count <= 0)
		return false;
	const int from = browsed >= 0 ? browsed : LyricsStage_line();
	const int next = (from < 0 ? 0 : from) + step;
	browsed = next < 0 ? 0 : next >= count ? count - 1
										   : next;
	return true;
}

int PlayerUI_browsedLine(void) {
	return browsed;
}

void PlayerUI_leaveBrowsing(void) {
	browsed = -1;
}

/* Why there are none, and what would help; NULL while there is nothing to say. */
static const char* lyrics_message(uint32_t now) {
	const LyricsState state = Lyrics_getState();
	if (state != LYRICS_SEARCHING)
		search_since = 0;
	else if (!search_since)
		search_since = now ? now : 1;
	switch (state) {
	case LYRICS_SEARCHING:
		return now - search_since >= SEARCH_SAY_MS ? N_("Looking for lyrics") : NULL;
	case LYRICS_INSTRUMENTAL:
		return N_("Instrumental");
	case LYRICS_NONE:
		return shows.no_words;
	default:
		return NULL;
	}
}

static const char* message_shown;

static void list_message(float strength) {
	const UIKitPalette* p = UIKit_palette();
	const char* message = T(message_shown);
	if (!message || strength <= 0.0f)
		return;
	const char* help = shows.music && !shows.elsewhere && Lyrics_getState() == LYRICS_NONE ? T("A .lrc file with the song's name is used first") : "";
	const uint64_t key = UISprites_key(UISprites_key(1, message), help);
	const int icon = DP(28), w = place.lyrics.w;
	const int h = icon + DP(8) + TTF_FontHeight(font.medium) + DP(2) + TTF_FontHeight(font.tiny);
	SDL_Surface* s = UIPicture_begin(&no_lyrics, key, w, h);
	if (s) {
		int width = 0, y = icon + DP(8);
		UIGlyphs_draw(s, UI_GLYPH_LYRICS, (SDL_Rect){(w - icon) / 2, 0, icon, icon}, p->text3);
		Text_measure(font.medium, message, &width, NULL);
		UIApp_drawTextFit(s, font.medium, message, p->text2, (w - width) / 2, y, width + 1);
		y += TTF_FontHeight(font.medium) + DP(2);
		if (help[0]) {
			Text_measure(font.tiny, help, &width, NULL);
			UIApp_drawTextFit(s, font.tiny, help, p->text3, (w - width) / 2, y, width + 1);
		}
		UIPicture_done(&no_lyrics, key, s);
	}
	UISprites_add(no_lyrics.surface, NULL, (SDL_Rect){place.lyrics.x, place.lyrics.y + (place.lyrics.h - h) / 2, w, h}, strength, NULL);
}

/* ------------------------------------------------------------- the page */

static char song_shown[PLAYBACK_URI_MAX];
static UIMotionTween flight;
static SDL_Rect flight_from;
static SDL_Rect cover_at; /* on the screen now */
static bool has_cover;
static uint64_t cover_id;
static uint32_t song_since;

static void list_page(void) {
	const uint32_t now = UIMotion_now();
	const float v = UIMotion_value(&view, now), in = UIMotion_value(&enter, now);
	Spectrum_setStrength((1.0f - share(v, 0.0f, 0.4f)) * in);
	LyricsStage_setStrength(share(v, 0.6f, 1.0f)); /* the cover has gone past it by then */

	SDL_Rect cover = UICoverFlight_between(place.cover[COVER_VIEW], place.cover[LYRICS_VIEW], v);
	cover = UICoverFlight_between(flight_from, cover, UIMotion_value(&flight, now));
	if (arrive_beside && !UIHost_reducedMotion()) /* the push that brings the other song in */
		cover.x -= (int)lroundf((float)(arrive_from * DP(4)) * sinf(UIMotion_value(&arrive, now) * 3.14159f));
	cover_at = cover;
	bool more = false;
	if (has_cover) {
		more = Sleeve_list(cover, shows.music ? 1.0f - share(v, 0.0f, 0.55f) : 0.0f,
						   UIMotion_isActive(&flight, now) ? 1.0f : in);
		UICoverFlight_seen(cover_id, cover);
	}
	more |= list_headings(v, now);
	list_message(share(v, 0.6f, 1.0f));
	const float beside = (1.0f - share(v, 0.0f, 0.4f)) * fmaxf(0.0f, UIMotion_value(&arrive, now) * 2.0f - 1.0f);
	if (about_text.surface && about_height > 0)
		UISprites_add(about_text.surface, &(SDL_Rect){0, 0, about_at.w, about_height}, about_at, beside, NULL);
	list_around(in * UIMotion_value(&arrive, now), now);
	UISprites_add(top_strip.surface, NULL, (SDL_Rect){0, 0, place.page.w, place.top}, in, NULL);
	if (timer_badge.surface)
		UISprites_add(timer_badge.surface, NULL, (SDL_Rect){timer_right - timer_badge.surface->w, (UIApp_headerHeight() - timer_badge.surface->h) / 2, timer_badge.surface->w, timer_badge.surface->h}, in, NULL);
	if (more || UIMotion_isActive(&view, now) || UIMotion_isActive(&enter, now) || UIMotion_isActive(&arrive, now) ||
		UIMotion_isActive(&flight, now) || UIMotion_isActive(&skipping, now))
		UISprites_again();
}

static void list_notes(void) {
	static bool noted;
	const uint32_t now = UIMotion_now();
	bool more = list_hud(cover_at, now);
	more |= list_notice(now);
	if (more || noted != more)
		UISprites_again(); /* one more frame without them */
	noted = more;
}

/* The page is dark in the light appearance as well. What is painted between two of its paintings, the time
 * above all, has to know that too. */
static void show_page(void) {
	UIKit_beginPlayerScope();
	list_page();
	UIKit_endPlayerScope();
}

static void show_timeline(void) {
	UIKit_beginPlayerScope();
	list_timeline();
	UIKit_endPlayerScope();
}

static void show_notes(void) {
	UIKit_beginPlayerScope();
	list_notes();
	UIKit_endPlayerScope();
}

static void drop_page(void) {
	page_open = false;
	song_shown[0] = '\0';
	message_shown = NULL;
	search_since = 0;
	drop_heading(&headings[COVER_VIEW]);
	drop_heading(&headings[LYRICS_VIEW]);
	drop_heading(&heading_before);
	UIPicture* const pictures[] = {&top_strip, &controls, &time_played, &time_whole, &hud, &notice, &no_lyrics,
								   &timer_badge, &about_text, &around[0], &around[1]};
	for (size_t i = 0; i < sizeof(pictures) / sizeof(pictures[0]); i++)
		UIPicture_drop(pictures[i]);
	UISprites_dropPicture(&line_picture);
	Sleeve_release();
}

void PlayerUI_reset(void) {
	UIEffects_liven(0.0f);
	drop_page();
	PlayerUI_clearFeedback();
	PlayerUI_clearVisualSnapshot();
	browsed = -1;
}

/* Beside what is told of the song; over it on a square screen, where it has the whole width. */
#define WAVE_OVER DP(38)
static int height_under_cover(void) {
	const int tiny = TTF_FontHeight(font.tiny);
	return DP(10) + word_height(TITLE) + DP(3) + word_height(ARTIST) + word_height(ALBUM) + DP(6) + WAVE_OVER + DP(5) + tiny /* the times */ + DP(8) + tiny; /* what is next */
}

/* `more`: so much is told under it besides */
static bool cover_is_over(const SDL_Surface* screen, int more, int* side) {
	const int room = screen->h - UIApp_headerHeight() - DP(DP_EDGE);
	const int beside = screen->w * 41 / 100 < room * 2 / 3 ? screen->w * 41 / 100 : room * 2 / 3;
	const int over = SDL_min(room - height_under_cover() - more, screen->w * 3 / 4);
	const bool is = UILayout_goesOver(beside, over);
	*side = (is ? over : beside) & ~1;
	return is;
}

int PlayerUI_coverSide(const SDL_Surface* screen) {
	int side;
	(void)cover_is_over(screen, 0, &side);
	return side;
}

static LyricsLook look_of(const PlayerPage* page) {
	return page->music && Gpu_can(GPU_TURNS) ? (LyricsLook)Settings_get(SET_WORDS_LOOK) : LYRICS_LINES; /* captions have no record */
}

static void lay_out(SDL_Surface* screen, const PlayerPage* page) {
	const int pad = DP(DP_EDGE), right = screen->w - DP(8), line = DP(1) + 2;
	const int under = DP(5) + TTF_FontHeight(font.tiny); /* the times */
	place.page = (SDL_Rect){0, 0, screen->w, screen->h};
	place.top = UIApp_headerHeight();

	/* The cover in the middle of the page. The title begins at its upper edge and the times
	 * end at its lower one, so that all of it is one thing. */
	const int room = screen->h - place.top - pad, tiny = TTF_FontHeight(font.tiny);
	int side;
	place.over = cover_is_over(screen, page->about ? tiny * 3 : 0, &side);
	const int record = page->music ? Sleeve_recordWidth(side) : 0;
	if (place.over) { /* the cover and its record in the middle, everything else under them from side to side */
		const int margin = DP(16), foot = screen->h - pad - tiny - DP(8), high = page->about ? DP(24) : WAVE_OVER;
		place.cover[COVER_VIEW] = (SDL_Rect){(screen->w - side - record) / 2, place.top, side, side};
		place.words_y = place.top + side + DP(8);
		place.column = margin;
		place.width = Spectrum_fitWidth(screen->w - margin * 2);
		place.wave = (SDL_Rect){margin, foot - under - high, place.width, high};
		place.row[COVER_VIEW] = foot - tiny / 2;
	} else {
		const SDL_Rect cover = {pad, place.top + (room - side) / 2 - DP(4), side, side};
		place.cover[COVER_VIEW] = cover;
		place.words_y = cover.y - DP(2); /* the letters, not their box, begin with the cover */
		place.column = cover.x + side + record + DP(12);
		place.width = Spectrum_fitWidth(right - place.column);
		/* under a title of two rows and all the rest there still has to be room for it */
		const int foot_row = cover.y + side - under + DP(1);
		const int words = (word_height(TITLE) + DP(1)) * 2 + word_height(ARTIST) + word_height(ALBUM) + DP(7);
		int high = page->about ? DP(30) : foot_row - cover.y - words;
		high = high > DP(48) ? DP(48) : high < DP(16) ? DP(16)
													  : high;
		place.wave = (SDL_Rect){place.column, foot_row - high, place.width, high};
		place.row[COVER_VIEW] = cover.y + side + DP(1) - tiny / 2;
	}
	Spectrum_setPosition(place.wave.x, place.wave.y, place.wave.w, place.wave.h);

	/* beside the lyrics it is as tall as the two lines of the song's name */
	const int small = word_height(TITLE) + DP(1) + word_height(ARTIST);
	const int small_top = playing.output_route == PLAYBACK_ROUTE_USB_DAC ? place.top + DP(22) : pad + TTF_FontHeight(font.tiny) + DP(12);
	place.cover[LYRICS_VIEW] = (SDL_Rect){pad, small_top, small, small};
	/* a line between the two times, over a last row with the buttons */
	int time_w = 0;
	char longest[12];
	snprintf(longest, sizeof(longest), "%s%s", page->speed > 0.0f ? "-" : "", length_ms() >= 3600000 ? "0:00:00" : "00:00");
	Text_measure(font.tiny, longest, &time_w, NULL);
	time_w += DP(8);
	place.left = pad;
	place.right = screen->w - pad;
	place.rail = (SDL_Rect){place.left + time_w, screen->h - pad - under - DP(4) - line, place.right - place.left - time_w * 2, line};
	place.row[LYRICS_VIEW] = screen->h - pad - TTF_FontHeight(font.tiny) / 2;
	const int stage = small_top + small + DP(8);
	/* a line that says how to leave needs its room; around the record it lies over what fades there, and the record stays as large as it is */
	const int foot = place.rail.y - DP(12) - (browsed >= 0 && look_of(page) == LYRICS_LINES ? TTF_FontHeight(font.tiny) + DP(9) : 0);
	place.lyrics = (SDL_Rect){pad, stage, screen->w - pad * 2, foot - stage};
}

/* Whose lyrics there are is asked every time, not only when the song changes: it may have
 * changed while the cover was shown, or in the dark, and they would be the last one's. */
static bool words_due;

/* Of a phone's song title, artist and length are known, and that is what words are found by. */
static bool is_song(void) {
	return playing.source == PLAYBACK_SOURCE_LOCAL || (playing.source == PLAYBACK_SOURCE_PHONE && playing.title[0]);
}

static void look_for_words(void) {
	words_due = false;
	if (!shows.music || !shows.words || !is_song())
		return;
	if (playing.state == PLAYBACK_STATE_TRANSITIONING)
		Lyrics_expect(playing.uri); /* its tags are not known yet */
	else {
		char title[PLAYBACK_TITLE_MAX], artist[PLAYBACK_TITLE_MAX], id[ONLINE_SONG_ID];
		snprintf(title, sizeof(title), "%s", playing.title);
		snprintf(artist, sizeof(artist), "%s", playing.secondary_title);
		if (OnlineSong_is(playing.uri))
			OnlineSong_forLyrics(playing.uri, title, sizeof(title), artist, sizeof(artist));
		else if (playing.source == PLAYBACK_SOURCE_LOCAL && NetCover_filmOf(playing.uri, id))
			SongName_trim(title); /* named as it was on YouTube */
		words_due = !Lyrics_find(playing.uri, artist, title, playing.duration_ms / 1000);
	}
}

/* The artwork is only looked for while the page is on the screen: a song that starts in
 * the dark gets it with the first frame after. */
static void look_for_more(bool cover_known, bool song_changed) {
	const char *artist = playing.secondary_title, *title = playing.title;
	char youtube_id[12];
	if (!is_song() || playing.state == PLAYBACK_STATE_TRANSITIONING || OnlineSong_is(playing.uri))
		return; /* its tags are known then; a song from the net has a picture of its own (ui_utils.c) */
	if (!cover_known && (song_changed || !NetCover_isLooking())) {
		/* yt-dlp downloads keep the video id in the filename; its thumbnail is
		 * the exact artwork, whereas an iTunes text search on YouTube titles
		 * ("... | OFFICIAL MUSIC VIDEO") usually misses or picks a wrong album. */
		if (NetCover_filmOf(playing.uri, youtube_id))
			NetCover_lookFilm(youtube_id);
		else if (artist[0] || title[0])
			NetCover_look(artist, title, playing.duration_ms / 1000);
	}
}

static void paint_room(SDL_Surface* screen, const TrackArtwork* artwork, bool keep) {
	UIArtworkKey key;
	track_artwork_key(artwork, &key);
	if (artwork->picture && UIEffects_renderAmbient(screen, artwork->picture, &key))
		return;
	if (keep && UIEffects_blitBackdrop(screen))
		return; /* the last cover's room while the new one loads */
	if (!artwork->picture && UIEffects_renderDefaultAmbient(screen))
		return; /* no cover at all: the theme's own */
	const UIKitPalette* p = UIKit_palette();
	UIEffects_fillRoom(screen, SDL_MapRGB(screen->format, p->bg[0], p->bg[1], p->bg[2]));
}

/* What only the other view has costs nothing once that has gone. */
static void settle_view(uint32_t now) {
	const bool still = !UIMotion_isActive(&view, now), lyrics = view.to > 0.5f;
	Spectrum_setRenderSuppressed(still && lyrics);
	if (still && !lyrics)
		LyricsStage_clear();
	if (still)
		drop_heading(&headings[lyrics ? COVER_VIEW : LYRICS_VIEW]);
}

static void show_view(bool lyrics, bool first, uint32_t now) {
	const float target = lyrics ? (float)LYRICS_VIEW : (float)COVER_VIEW;
	if (first)
		UIMotion_snap(&view, target);
	else if (view.to != target)
		run_from = now + VIEW_MS;
	UIMotion_retargetLocal(&view, target, now, VIEW_MS, UI_EASE_IN_OUT_CUBIC);
	if (!lyrics)
		browsed = -1;
}

void PlayerUI_render(SDL_Surface* screen, StatusSign show_setting, const PlayerPage* page) {
	const uint32_t now = UIMotion_now();
	UIKit_beginPlayerScope();
	UIApp_enterPlayerPage("player");
	if (!playing_known)
		(void)PlayerUI_captureVisualSnapshot();
	shows.music = page->music;
	shows.elsewhere = page->elsewhere;
	shows.words = page->words;
	shows.live = page->live;
	shows.speed = page->speed;
	shows.buffer = page->buffer;
	shows.duration_ms = page->duration_ms;
	snprintf(shows.stream, sizeof(shows.stream), "%s", page->stream ? page->stream : "");
	snprintf(shows.no_words, sizeof(shows.no_words), "%s", page->no_words ? page->no_words : "");
	const char* song = page->id ? page->id : playing.stable_id[0] ? playing.stable_id
																  : playing.uri;
	const bool first = !page_open, song_changed = strcmp(song_shown, song) != 0;
	if (first) {
		UIMotion_snap(&flight, 1.0f);
		UIMotion_snap(&enter, 0.0f);
		UIMotion_retargetLocal(&enter, 1.0f, now, ENTER_MS, UI_EASE_OUT_CUBIC);
		page_open = true;
	}
	if (song_changed) {
		snprintf(song_shown, sizeof(song_shown), "%s", song);
		song_since = now;
		browsed = -1;
		const bool back = !first && last_skip == PLAYER_BUTTON_PREVIOUS && now - last_skip_at < 3000u;
		arrive_from = back ? -1 : 1;
		if (!first && page->music) /* every song turns the record once, one album or not */
			Sleeve_nextTrack(back);
	}
	const bool lyrics = page->words;
	look_for_words();
	show_view(lyrics, first, now);
	lay_out(screen, page);
	if (first)
		UIMotion_snap(&line_y, (float)Spectrum_lineY());
	UIMotion_retargetLocal(&line_y, (float)Spectrum_lineY(), now, UI_MOTION_SLOW_MS, UI_EASE_OUT_CUBIC);

	/* The cover. A borrowed one is locked against the thread that fetches: it has to be
	 * given back before anything new is asked for. */
	static bool work_due;
	TrackArtwork artwork = {0};
	if (!page->on_the_way)
		artwork = begin_track_artwork(screen, &playing, place.cover[COVER_VIEW].w);
	work_due = page->music && (work_due || song_changed);
	if (page->music && (work_due || !artwork.picture)) {
		const bool known = artwork.picture || artwork.searching;
		end_track_artwork(&artwork);
		look_for_more(known, work_due);
		work_due = playing.state == PLAYBACK_STATE_TRANSITIONING;
		artwork = begin_track_artwork(screen, &playing, place.cover[COVER_VIEW].w);
	}
	/* the last one stays until the card has answered and, for a moment, the network */
	const bool wait = !artwork.picture && (artwork.searching || (artwork.fetching && Sleeve_hasArtwork())) &&
					  now - song_since < COVER_WAIT_MS;
	const bool keep = wait && Sleeve_hasArtwork();
	if (!wait)
		make_track_artwork(&artwork, &playing, page->cover_name, place.cover[COVER_VIEW].w);
	paint_room(screen, &artwork, keep);
	has_cover = Sleeve_set(artwork.picture, artwork.id, keep, page->music, is_running(), place.cover[COVER_VIEW].w,
						   place.cover[LYRICS_VIEW].w);
	if (!wait)
		cover_id = strtoull(artwork.id, NULL, 16);
	/* It comes from where the page before had it, though from the net it may be there a moment later. */
	static uint32_t flies_until;
	if (first)
		flies_until = UICoverFlight_from(cover_id, &flight_from) || UICoverFlight_opened(&flight_from) ? now + FLIGHT_WAIT_MS : 0;
	if (flies_until && has_cover) {
		if ((int32_t)(flies_until - now) > 0)
			UIMotion_startLocal(&flight, 0.0f, 1.0f, now, UI_COVER_FLIGHT_MS, UI_EASE_OUT_CUBIC);
		flies_until = 0;
	}
	if (!wait)
		Spectrum_setCover(artwork.picture, artwork.id);
	end_track_artwork(&artwork);

	/* the song's name, in both views while the page is between them */
	const int target = lyrics ? LYRICS_VIEW : COVER_VIEW;
	Heading last = {0};
	if (song_changed && !first) {
		last = headings[target];
		memset(&headings[target], 0, sizeof(headings[target]));
	}
	if (!page->about)
		set_about("", 1, 0);
	const bool new_words = set_heading(&headings[target], target, page);
	if (last.words[TITLE].surface) {
		drop_heading(&heading_before);
		heading_before = last;
	}
	if (first || (song_changed && new_words)) {
		UIMotion_startLocal(&arrive, 0.0f, 1.0f, now, ARRIVE_MS, UI_EASE_OUT_CUBIC);
		arrive_beside = !first;
		run_from = now;
	}
	if (UIMotion_isActive(&view, now))
		(void)set_heading(&headings[1 - target], 1 - target, page);

	paint_top(show_setting, page);
	paint_controls(page);
	paint_around(page->previous, page->next);
	if (lyrics || UIMotion_isActive(&view, now))
		LyricsStage_place(place.lyrics, look_of(page));
	settle_view(now);
	UIPlayerLayers_registerRelease(drop_page);
	UISprites_show(show_page, UI_SPRITES_CARDS);
	UISprites_show(show_timeline, UI_SPRITES_PLAYER);
	UISprites_show(show_notes, UI_SPRITES_NOTE);
	UIKit_endPlayerScope();
}

void render_playing(SDL_Surface* screen, StatusSign show_setting, bool shuffle_enabled,
					bool repeat_enabled, int track_number, int track_count, const char* previous, const char* next) {
	const PlayerPage page = {.number = track_number, .count = track_count, .previous = previous, .next = next, .words = Settings_get(SET_WORDS), .no_words = "No lyrics for this song", .music = true, .shuffle = shuffle_enabled, .repeat = repeat_enabled};
	PlayerUI_render(screen, show_setting, &page);
}

/* Where the song is for the ear, for its words: the clock counts what the device has taken, a block
 * at a time. This one goes on steadily and only leans towards that. */
static int heard_ms(bool running) {
	static float at;
	static uint32_t looked_at;
	const uint32_t now = UIMotion_now();
	const float aim = (float)(playing.position_ms - (running ? Player_soundDelayMs() : 0));
	const float steady = at + (float)(now - looked_at) * (playing.speed > 0.0f ? playing.speed : 1.0f);
	at = !running || fabsf(aim - steady) > 250.0f ? aim : steady + (aim - steady) * 0.1f;
	looked_at = now;
	return at > 0.0f ? (int)at : 0;
}

static bool tick(void) {
	const uint32_t now = UIMotion_now();
	bool present = timeline_has_moved();
	present |= paint_timer();
	/* before the visualiser is listed, which is before the times are */
	Spectrum_setPlayhead(shows.live ? -1 : played_to(rail_at(now)));
	settle_view(now);
	if (words_due)
		look_for_words();
	if (Spectrum_needsRefresh()) {
		Spectrum_renderGPU_NoPresent();
		present = true;
	}
	UIEffects_liven(Settings_get(SET_EFFECTS) == UI_EFFECTS_HIGH && !Settings_get(SET_STILL) ? Spectrum_pulse() : 0.0f);
	if (shows.words) {
		const char* message = lyrics_message(now);
		present |= message != message_shown;
		message_shown = message;
		const bool running = playing.state == PLAYBACK_STATE_PLAYING;
		LyricsStage_browse(browsed);
		const int position_ms = heard_ms(running);
		if (LyricsStage_needsRefresh(position_ms, running)) {
			LyricsStage_render(position_ms, running);
			present = true;
		}
	}
	return present;
}

bool PlayerUI_tick(void) {
	if (!page_open || !playing_known)
		return false;
	UIKit_beginPlayerScope();
	const bool present = tick();
	UIKit_endPlayerScope();
	return present;
}
