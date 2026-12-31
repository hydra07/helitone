#include "ui_lyrics.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "line_break.h"
#include "lyrics.h"
#include "page.h"
#include "settings.h"
#include "ui_sleeve.h"
#include "nxui/app/ui_player_layers.h"
#include "nxui/app/ui_sprites.h"

#define TEXT_DP 17
#define AROUND_DP 14  /* beside the record there is less room: a line that breaks leaves none for its neighbours */
#define MEANING_DP 12 /* the same in another language, under it */
#define ROWS 14		  /* on the page or just outside it */
#define PARTS 3		  /* rows of text one line may take */
#define MEANINGS 2	  /* and its meaning */
#define ANCHOR 0.36f  /* of the height: more of what comes than of what was */
#define INTRO_MS 4000 /* silence worth counting down */
#define BREAK_MS 6500
#define NOT_YET 0.42f  /* light of a word that is not sung yet */
#define EDGE_STEPS 8   /* of the soft edge of the light */
#define LIFT_MS 140.0f /* a word rises as it is sung */
#define SINK_MS 260.0f

static const SDL_Color white = {255, 255, 255, 255};

/* ------------------------------------------------------------- the song */

/* A line, or a break between two of them. */
typedef struct {
	int start_ms, end_ms;
	int line;	  /* -1: a break */
	int parts;	  /* rows of text, 0 while nobody has measured it */
	int meanings; /* and under them */
} Item;

static Item* items;
static int item_count;
static bool untimed;
static uint64_t version = UINT64_MAX;

/* About when a line has been sung, where the lyrics do not say. */
static int sung_until(const LyricLine* line) {
	int letters = 0;
	for (const char* p = line->text; *p; p++)
		letters += ((unsigned char)*p & 0xC0) != 0x80;
	const int guess = line->start_ms + 1200 + 85 * letters;
	return line->end_ms < guess ? line->end_ms : guess;
}

static void load_items(void) {
	version = Lyrics_getVersion();
	untimed = Lyrics_getState() == LYRICS_PLAIN;
	const int lines = Lyrics_getLineCount();
	free(items);
	items = lines > 0 ? malloc(sizeof(*items) * ((size_t)lines * 2 + 1)) : NULL;
	item_count = 0;
	int silent_from = 0;
	for (int i = 0; items && i < lines; i++) {
		LyricLine line;
		if (!Lyrics_getLine(i, &line))
			break;
		if (!untimed && line.start_ms - silent_from >= (i ? BREAK_MS : INTRO_MS))
			items[item_count++] = (Item){silent_from, line.start_ms, -1, 0, 0};
		items[item_count++] = (Item){line.start_ms, line.end_ms, i, 0, 0};
		silent_from = sung_until(&line);
	}
}

/* The last item that has begun, -1 before the first. */
static int item_at(int position_ms) {
	int low = 0, high = item_count;
	while (low < high) {
		const int middle = (low + high) / 2;
		if (items[middle].start_ms <= position_ms)
			low = middle + 1;
		else
			high = middle;
	}
	return low - 1;
}

static int item_of_line(int line) {
	for (int i = 0; i < item_count; i++)
		if (items[i].line == line)
			return i;
	return -1;
}

/* ------------------------------------------------------------- text */

static SDL_Rect stage;
static bool placed;

/* Around the record. Rows are laid out one under the other as ever, and that way up or down the page becomes a way along a ring that touches the
 * record where the level line begins; it is wider than the record, or the others would stand too steep to be read. */
static bool around;
static SDL_Rect whole_stage;
static SDL_Point hub;
static int record_side, rim; /* from its middle to the level line */
#define RING 9.0f			 /* times `rim` */
static float turned;		 /* the record, by now */
#define SMALLER 0.18f		 /* the others are, beside the one that is level */
#define FADES_FROM 0.40f	 /* of the height, from the level one; and there they are gone */
#define FADES_TO 0.80f
#define BRIGHTER 1.35f	  /* they are fewer than in the list of lines, and each is to be read */
#define RECORD_LIGHT 0.5f /* it has a picture on it, and the words come first */

static TTF_Font* text_font(void) {
	TTF_Font* face = Text_size(DP(around ? AROUND_DP : TEXT_DP));
	return face ? face : font.large;
}

static int part_height(void) {
	return TTF_FontHeight(text_font()) + DP(1);
}

static TTF_Font* meaning_font(void) {
	TTF_Font* face = Text_size(DP(MEANING_DP));
	return face ? face : font.small;
}

static const char* whole = ""; /* the line that is measured, for its parts have to be in one font */
static TTF_Font* measured;

static int width_of(const char* text, size_t length) {
	char part[sizeof(((LyricLine*)0)->text)];
	memcpy(part, text, length);
	part[length] = '\0';
	return length ? Text_widthOfPart(measured, whole, part) : 0;
}

static int break_text(TTF_Font* face, const char* text, LinePart* parts, int most) {
	whole = text;
	measured = face;
	return LineBreak_rows(text, stage.w, width_of, parts, most);
}

/* How many rows it takes, with its meaning: from when it is first asked for */
static const Item* measure(int item) {
	Item* i = &items[item];
	if (i->line >= 0 && i->parts == 0) {
		LyricLine line = {0};
		LinePart parts[PARTS];
		const bool there = Lyrics_getLine(i->line, &line);
		i->parts = there ? break_text(text_font(), line.text, parts, PARTS) : 1;
		i->parts = i->parts < 1 ? 1 : i->parts;
		i->meanings = there ? break_text(meaning_font(), line.meaning, parts, MEANINGS) : 0;
	}
	return i;
}

/* ------------------------------------------------------------- the page */

/* One item on the page. */
typedef struct {
	int item;		   /* -1: free */
	SDL_Surface* text; /* white; its texture is the sprite */
	SDL_Surface* meaning;
	int parts, widths[PARTS];
	int words; /* with times: where each begins, in pixels, all parts in a row */
	int word_x[LYRIC_WORDS_MAX], word_after[LYRIC_WORDS_MAX], word_length[LYRIC_WORDS_MAX];
	float y, speed, goal; /* of its top */
	float wait;			  /* seconds until it sets off */
	float light;
} Row;

static Row rows[ROWS];
static bool rows_ready; /* rows[].item is meaningful */
static int browsed = -1;
static uint32_t left_browse; /* when it ended */
#define LEAVE_MS 150u
static int focus = -1; /* the item the page is centred on */
static bool singing;   /* and whether it is being sung */
static bool moving;
static float shown;			  /* 0..1 since the lyrics came on */
static float strength = 1.0f; /* as the page wants them */
static float bar_light;		  /* the glass under a browsed line */
static uint32_t last_tick;
static bool ticking;
static int now_ms;
static bool layout_due;

static void drop(SDL_Surface** picture) {
	if (*picture) {
		Gpu_drop(*picture);
		SDL_FreeSurface(*picture);
	}
	*picture = NULL;
}

static void row_free(Row* row) {
	drop(&row->text);
	drop(&row->meaning);
	memset(row, 0, sizeof(*row));
	row->item = -1;
}

static void free_rows(void) {
	for (int i = 0; i < ROWS; i++) {
		if (!rows_ready)
			memset(&rows[i], 0, sizeof(rows[i]));
		row_free(&rows[i]);
	}
	rows_ready = true;
	focus = -1;
	singing = false;
}

static Row* row_of(int item) {
	for (int i = 0; i < ROWS; i++)
		if (item >= 0 && rows[i].item == item)
			return &rows[i];
	return NULL;
}

static int height_of(int item) {
	if (items[item].line < 0) /* a break takes room only while it lasts */
		return item == focus ? DP(16) : 0;
	const Item* i = measure(item);
	return i->parts * part_height() + i->meanings * TTF_FontHeight(meaning_font());
}

static int gap_after(int item) {
	return height_of(item) > 0 ? DP(around ? 6 : 10) : 0;
}

/* A text in its rows as one picture; `widths` of them */
static SDL_Surface* painted(TTF_Font* face, const char* text, int height, const LinePart* parts, int count, int widths[PARTS]) {
	SDL_Surface* rendered[PARTS] = {NULL};
	int width = 1;
	for (int i = 0; i < count; i++) {
		char part[sizeof(((LyricLine*)0)->text)];
		const size_t length = (size_t)(parts[i].to - parts[i].from);
		memcpy(part, text + parts[i].from, length);
		part[length] = '\0';
		rendered[i] = Text_renderPart(face, text, part, white);
		widths[i] = rendered[i] ? rendered[i]->w : 0;
		width = widths[i] > width ? widths[i] : width;
	}
	SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, width, height * (count > 0 ? count : 1), 32, SDL_PIXELFORMAT_ARGB8888);
	for (int i = 0; i < count; i++) {
		if (rendered[i] && s) {
			SDL_SetSurfaceBlendMode(rendered[i], SDL_BLENDMODE_NONE);
			SDL_BlitSurface(rendered[i], NULL, s, &(SDL_Rect){0, i * height, 0, 0});
		}
		SDL_FreeSurface(rendered[i]);
	}
	return s;
}

static void paint(Row* row) {
	LyricLine line;
	LinePart parts[PARTS];
	if (row->text || items[row->item].line < 0 || !Lyrics_getLine(items[row->item].line, &line))
		return;
	if (line.meaning[0]) {
		int widths[PARTS];
		const int count = break_text(meaning_font(), line.meaning, parts, MEANINGS);
		row->meaning = count ? painted(meaning_font(), line.meaning, TTF_FontHeight(meaning_font()), parts, count, widths) : NULL;
	}
	row->parts = break_text(text_font(), line.text, parts, PARTS);
	row->text = painted(text_font(), line.text, part_height(), parts, row->parts, row->widths);
	/* where each word begins */
	row->words = 0;
	for (int w = 0; w < line.word_count; w++) {
		int x = 0;
		for (int i = 0; i < row->parts; i++) {
			if (line.words[w].at < parts[i].to) {
				const int inside = line.words[w].at - parts[i].from;
				x += inside > 0 ? width_of(line.text + parts[i].from, (size_t)inside) : 0;
				break;
			}
			x += row->widths[i];
		}
		row->word_x[row->words] = x;
		row->word_length[row->words] = line.words[w].length;
		row->word_after[row->words++] = line.words[w].after;
	}
}

static float smooth(float t) {
	t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f
								   : t;
	return t * t * (3.0f - 2.0f * t);
}

static int whole_width(const Row* row) {
	int whole = 0;
	for (int i = 0; i < row->parts; i++)
		whole += row->widths[i];
	return whole;
}

/* How long a word is sung for. Where that is not known, one before a pause is done within a second. */
static int sung_for(const Row* row, int w) {
	const Item* item = &items[row->item];
	const int next_at = w + 1 < row->words ? row->word_after[w + 1] : item->end_ms - item->start_ms;
	const int until = next_at - row->word_after[w];
	const int length = row->word_length[w] > 0 ? row->word_length[w] : until > 1000 ? 1000
																					: until;
	return length > 1 ? length : 1;
}

/* The word being sung stands a little higher than the others, 0..1. */
static float lift_of(const Row* row, int w) {
	const int since = now_ms - items[row->item].start_ms - row->word_after[w];
	return since <= 0 ? 0.0f : smooth((float)since / LIFT_MS) * (1.0f - smooth((float)(since - sung_for(row, w)) / SINK_MS));
}

/* How far the light has come in a line without times for its words, in pixels; its whole length when
 * it is through. */
static int light_reach(const Row* row) {
	const Item* item = &items[row->item];
	const float time = fmaxf(320.0f, fminf(850.0f, (float)(item->end_ms - item->start_ms) * 0.4f));
	const float left = 1.0f - fminf(1.0f, fmaxf(0.0f, (float)(now_ms - item->start_ms) / time));
	return (int)((float)whole_width(row) * (1.0f - left * left) + 0.5f);
}

static bool is_through(const Row* row) {
	const int last = row->words - 1;
	return last < 0 ? light_reach(row) >= whole_width(row) : now_ms - items[row->item].start_ms >= row->word_after[last] + sung_for(row, last) + SINK_MS;
}

/* The light an item should have, by its distance from the middle one. */
static float light_goal(int item) {
	static const float after[] = {0.50f, 0.40f, 0.30f, 0.22f, 0.16f}, before[] = {0.30f, 0.20f, 0.14f, 0.1f, 0.08f};
	static const float chosen[] = {0.62f, 0.5f, 0.38f, 0.28f, 0.2f}, drift[] = {0.92f, 0.8f, 0.62f, 0.45f, 0.3f};
	int away = 0;
	for (int i = item < focus ? item : focus; i < (item < focus ? focus : item); i++)
		away += items[i].line >= 0; /* a break is no distance */
	const int step = away < 5 ? away : 4;
	if (items[item].line < 0)
		return item == focus && singing && browsed < 0 ? 1.0f : 0.0f;
	if (browsed >= 0)
		return item == focus ? 1.0f : chosen[step > 0 ? step - 1 : 0];
	if (untimed)
		return drift[step];
	if (item == focus)
		return singing ? 1.0f : after[0];
	return item < focus ? before[step > 0 ? step - 1 : 0] : after[step > 0 ? step - 1 : 0];
}

static int anchor(void) {
	if (around)
		return hub.y - stage.y;
	return (int)((float)stage.h * (browsed >= 0 ? 0.44f : ANCHOR));
}

/* Give every item on the page its place, with `focus` at the anchor. `follow` is the
 * direction the page moves in: the lines ahead of it set off first. */
static void lay_out(int follow, bool cut) {
	const int around = part_height() * 2;
	const int top = anchor() - height_of(focus) / 2;
	bool used[ROWS] = {false};
	const Row* middle = row_of(focus);
	const float shift = middle && !cut ? middle->y - (float)top : 0.0f;
	for (int way = -1; way <= 1; way += 2) {
		int y = top;
		for (int item = focus; item >= 0 && item < item_count; item += way) {
			if (item != focus)
				y += way > 0 ? height_of(item - 1) + gap_after(item - 1) : -height_of(item) - gap_after(item);
			if (y > stage.h + around || y + height_of(item) < -around)
				break;
			Row* row = row_of(item);
			if (!row) {
				for (int i = 0; i < ROWS && !row; i++)
					if (!used[i] && rows[i].item < 0)
						row = &rows[i];
				for (int i = 0; i < ROWS && !row; i++)
					if (!used[i] && (rows[i].y > (float)stage.h || rows[i].y < (float)-around))
						row = &rows[i];
				if (!row)
					break;
				row_free(row);
				row->item = item;
				row->y = (float)y + shift; /* it comes along with the others */
			}
			used[row - rows] = true;
			if (cut) {
				row->y = (float)y;
				row->speed = 0.0f;
				row->light = 0.0f;
			}
			const int behind = follow > 0 ? item - focus : focus - item;
			if (cut)
				row->wait = 0.0f;
			else if ((float)y != row->goal)
				row->wait = 0.034f * (float)(behind > 0 ? (behind < 6 ? behind : 6) : 0);
			row->goal = (float)y;
		}
	}
	for (int i = 0; i < ROWS; i++)
		if (!used[i] && rows[i].item >= 0)
			row_free(&rows[i]);
	layout_due = false;
}

/* Lyrics without times: the page follows the song instead of stepping from line to
 * line. How far it is past the middle of the current one, in pixels. */
static int drifted;

static int drift(void) {
	if (!untimed || browsed >= 0 || focus < 0)
		return 0;
	const Item* here = &items[focus];
	const float part = fmaxf(0.0f, fminf(1.0f, (float)(now_ms - here->start_ms) /
												   fmaxf(1.0f, (float)(here->end_ms - here->start_ms))));
	return (int)(part * (float)(height_of(focus) + gap_after(focus)));
}

/* A spring that all but stops on arrival. */
static bool move_row(Row* row, float dt) {
	const float pull = 165.0f, brake = 22.0f, goal = row->goal - (float)drifted;
	if (row->wait > 0.0f) {
		row->wait -= dt;
		if (row->wait > 0.0f)
			return true;
		dt = -row->wait;
		row->wait = 0.0f;
	}
	while (dt > 0.0f) {
		const float step = dt < 0.006f ? dt : 0.006f;
		row->speed += ((goal - row->y) * pull - row->speed * brake) * step;
		row->y += row->speed * step;
		dt -= step;
	}
	if (fabsf(goal - row->y) < 0.4f && fabsf(row->speed) < 6.0f) {
		row->y = goal;
		row->speed = 0.0f;
		return false;
	}
	return true;
}

/* ------------------------------------------------------------- sprites */

static SDL_Surface* dot; /* one of the three */
#define BARS (PARTS * (MEANINGS + 1))
static SDL_Surface* bars[BARS]; /* the glass under a browsed line, by its rows of text; and those with a meaning */

/* A white shape with round corners, `alpha` strong and a little brighter at its top edge. */
static SDL_Surface* rounded(int w, int h, float r, float alpha, float edge) {
	SDL_Surface* s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
	for (int y = 0; s && y < h; y++) {
		uint32_t* row = (uint32_t*)((uint8_t*)s->pixels + (size_t)y * s->pitch);
		const float dy = fmaxf(0.0f, fmaxf(r - (float)y - 0.5f, (float)y + 0.5f - ((float)h - r)));
		const float a = alpha + edge * fmaxf(0.0f, 1.0f - (float)y / 3.0f);
		for (int x = 0; x < w; x++) {
			const float dx = fmaxf(0.0f, fmaxf(r - (float)x - 0.5f, (float)x + 0.5f - ((float)w - r)));
			const float cover = dx > 0.0f && dy > 0.0f ? r + 0.5f - sqrtf(dx * dx + dy * dy) : r + 0.5f - fmaxf(dx, dy);
			row[x] = (uint32_t)(a * fmaxf(0.0f, fminf(1.0f, cover)) + 0.5f) << 24 | 0xFFFFFFu;
		}
	}
	return s;
}

/* The row that is listed now, when they are around the record: painted as if it were level, and turned round the hub */
static struct {
	float angle, scale, light;
} slant;

static void add_slanted(SDL_Surface* picture, const SDL_Rect* cut, int x, int y, int w, int h, float alpha) {
	const float s = slant.scale, c = cosf(slant.angle), d = sinf(slant.angle);
	const float ring = (float)rim * RING, left = (float)(hub.x + rim) - ring; /* its middle */
	const float out = ring + ((float)(x - hub.x - rim) + (float)w * 0.5f) * s, aside = ((float)(y - hub.y) + (float)h * 0.5f) * s;
	const float mx = left + out * c - aside * d, my = (float)hub.y + out * d + aside * c;
	const SDL_FRect at = {mx - (float)w * s * 0.5f, my - (float)h * s * 0.5f, (float)w * s, (float)h * s};
	alpha *= slant.light;
	if (alpha >= 1.0f)
		(void)Gpu_addTurnedPart(Gpu_texture(picture), cut, &at, slant.angle, (Uint8)fminf(255.0f, alpha), &whole_stage);
}

static void add(SDL_Surface* picture, const SDL_Rect* cut, int x, int y, int w, int h, float light) {
	const float alpha = 255.0f * light * shown * strength;
	if (around) {
		if (picture && alpha >= 1.0f && w > 0 && h > 0)
			add_slanted(picture, cut, x, y, w, h, alpha);
		return;
	}
	if (picture && alpha >= 1.0f && w > 0 && h > 0)
		Gpu_add(Gpu_texture(picture), cut, &(SDL_Rect){x, y, w, h},
				(Uint8)fminf(255.0f, alpha), &stage);
}

/* From `from` to `to` of a line, in pixels, all its rows of text in one. */
static void add_text(const Row* row, int from, int to, int y, float light) {
	const int h = part_height();
	int before = 0;
	for (int i = 0; i < row->parts; i++) {
		const int left = from > before ? from - before : 0, right = to - before < row->widths[i] ? to - before : row->widths[i];
		if (left < right)
			add(row->text, &(SDL_Rect){left, i * h, right - left, h}, stage.x + left, y + i * h, right - left, h, light);
		before += row->widths[i];
	}
}

/* The light with its soft edge, from `from` up to `reach` and no further than `to`. */
static void add_light(const Row* row, int from, int to, int reach, int step, int y) {
	add_text(row, from, reach < to ? reach : to, y, 1.0f);
	for (int e = 0; e < EDGE_STEPS; e++) {
		const int x = reach + e * step;
		add_text(row, x > from ? x : from, x + step < to ? x + step : to, y, (1.0f - ((float)e + 0.5f) / EDGE_STEPS) * 0.9f);
	}
}

/* Word by word: those that were sung are lit and those to come are not, in as few pieces as it takes;
 * the one being sung fills and stands higher. */
static void list_words(const Row* row, int y) {
	const int since = now_ms - items[row->item].start_ms, whole = whole_width(row), step = DP(2);
	int from = 0; /* of the piece that is not out yet */
	for (int w = 0; w < row->words; w++) {
		const int x = w ? row->word_x[w] : 0, end = w + 1 < row->words ? row->word_x[w + 1] : whole;
		const float part = (float)(since - row->word_after[w]) / (float)sung_for(row, w);
		const int up = (int)lroundf(lift_of(row, w) * (float)DP(3) * 0.5f);
		if (part >= 1.0f && up == 0)
			continue; /* goes out with the others before it */
		if (x > from) {
			add_text(row, from, x, y, 1.0f);
			from = x;
		}
		if (part <= 0.0f)
			break;
		const int edge = step * EDGE_STEPS;
		add_text(row, x, end, y - up, row->light);
		add_light(row, x, end, part >= 1.0f ? end : x - edge + (int)((float)(end - x + edge) * part), step, y - up);
		from = end;
	}
	const int last = row->words - 1;
	add_text(row, from, whole, y, since >= row->word_after[last] + sung_for(row, last) ? 1.0f : row->light);
}

static void list_line(const Row* row, int y) {
	const bool lit = row->item == focus && singing && browsed < 0 && !untimed;
	/* what is not sung yet, under the light */
	const bool half = lit && !is_through(row);
	if (row->meaning)
		add(row->meaning, NULL, stage.x, y + row->parts * part_height(), row->meaning->w, row->meaning->h, lit ? 0.72f : row->light * 0.72f);
	if (half && row->words > 0) {
		list_words(row, y);
		return;
	}
	add(row->text, NULL, stage.x, y, row->text->w, row->text->h, lit && !half ? 1.0f : row->light);
	if (half)
		add_light(row, 0, whole_width(row), light_reach(row), DP(4), y);
}

/* Three dots that breathe, fill one after the other and shrink away as singing resumes. */
static void list_dots(const Row* row, int y) {
	const Item* item = &items[row->item];
	const float done = (float)(now_ms - item->start_ms) / (float)(item->end_ms - item->start_ms);
	const float left = (float)(item->end_ms - now_ms) / 450.0f;
	const float size = (float)DP(6) * (1.0f + 0.10f * sinf((float)now_ms * 0.0032f)) *
					   smooth(fminf(1.0f, left));
	if (!dot)
		dot = rounded(DP(12), DP(12), (float)DP(6), 255.0f, 0.0f);
	for (int i = 0; i < 3; i++) {
		const int d = (int)lroundf(size), step = DP(11);
		add(dot, NULL, stage.x + DP(4) + i * step - d / 2,
			y + DP(8) - d / 2, d, d,
			row->light * (0.28f + 0.72f * smooth(done * 3.0f - (float)i)));
	}
}

/* False: it is on the far side of the record. */
static bool slant_of(const Row* row) {
	const float aside = row->y + (float)height_of(row->item) * 0.5f - (float)anchor(), high = (float)whole_stage.h;
	const float away = fminf(1.0f, fabsf(aside) / ((float)part_height() * 1.8f));
	/* as much nearer as they are smaller, so that two rows of text have room above and below two others */
	slant.angle = (aside - copysignf((float)height_of(row->item) * 0.5f * SMALLER * smooth(away), aside)) / ((float)rim * RING);
	slant.scale = 1.0f - SMALLER * smooth(away);
	slant.light = (1.0f - smooth((fabsf(aside) / high - FADES_FROM) / (FADES_TO - FADES_FROM))) * (1.0f + (BRIGHTER - 1.0f) * smooth(away));
	return slant.light > 0.0f;
}

static void list_around(void) {
	(void)Sleeve_listRecord(hub, record_side, turned, strength * RECORD_LIGHT);
	Gpu_fadeBegin();
	for (int i = 0; i < ROWS; i++) {
		const Row* row = &rows[i];
		if (row->item < 0 || !slant_of(row))
			continue;
		const int y = hub.y - height_of(row->item) / 2;
		if (items[row->item].line < 0)
			list_dots(row, y);
		else if (row->text)
			list_line(row, y);
	}
	Gpu_fadeEnd(whole_stage.y, DP(10), whole_stage.y + whole_stage.h, DP(12), false);
}

static void list_sprites(void) {
	if (!placed || shown <= 0.0f || !items)
		return;
	/* The glass stays where it is and the lines glide under it. */
	if (bar_light > 0.01f && focus >= 0 && items[focus].line >= 0) {
		const int pad = DP(5), h = height_of(focus) + pad * 2;
		SDL_Surface** bar = &bars[items[focus].parts - 1 + items[focus].meanings * PARTS];
		if (!*bar)
			*bar = rounded(stage.w + pad * 2, h, (float)DP(11), 30.0f, 34.0f);
		if (*bar)
			Gpu_add(Gpu_texture(*bar), NULL, &(SDL_Rect){stage.x - pad, stage.y + anchor() - h / 2, (*bar)->w, h}, (Uint8)(255.0f * bar_light * shown * strength), NULL);
	}
	if (around) {
		list_around();
		return;
	}
	/* the firmware lets them dissolve towards the edges, as its own lists do */
	Gpu_fadeBegin();
	for (int i = 0; i < ROWS; i++) {
		const Row* row = &rows[i];
		if (row->item < 0 || row->y >= (float)stage.h || row->y + (float)height_of(row->item) <= 0.0f)
			continue;
		if (items[row->item].line < 0)
			list_dots(row, stage.y + (int)lroundf(row->y));
		else if (row->text)
			list_line(row, stage.y + (int)lroundf(row->y));
	}
	Gpu_fadeEnd(stage.y, DP(16), stage.y + stage.h, DP(20), false);
}

/* ------------------------------------------------------------- the page's side */

void LyricsStage_place(SDL_Rect area, LyricsLook look) {
	UIPlayerLayers_registerRelease(LyricsStage_clear);
	const bool was = around;
	around = look == LYRICS_AROUND && Gpu_can(GPU_TURNS);
	whole_stage = (SDL_Rect){0, area.y, area.x * 2 + area.w, area.h};
	if (around) { /* half of the record, for the words are what is read */
		const int by_height = area.h * 46 / 100, by_width = area.w * 20 / 100, radius = by_height < by_width ? by_height : by_width;
		record_side = radius * 2;
		rim = radius + DP(9);
		hub = (SDL_Point){radius * 5 / 100, area.y + area.h / 2};
		area.w = area.x + area.w - (hub.x + rim);
		area.x = hub.x + rim;
	}
	if (area.w != stage.w || around != was) { /* the lines break elsewhere */
		free_rows();
		version = UINT64_MAX;
		for (int i = 0; i < BARS; i++)
			drop(&bars[i]);
	}
	layout_due = layout_due || area.h != stage.h;
	stage = area;
	placed = area.w > 0 && area.h > 0;
	UISprites_keep(list_sprites);
}

void LyricsStage_setStrength(float now) {
	strength = now;
}

void LyricsStage_browse(int line) {
	layout_due = layout_due || (line >= 0) != (browsed >= 0);
	if (line < 0 && browsed >= 0)
		left_browse = SDL_GetTicks();
	browsed = line;
}

static int wanted_focus(bool* sung) {
	const int chosen = browsed >= 0 ? item_of_line(browsed) : -1;
	const int item = item_at(now_ms);
	*sung = chosen < 0 && item >= 0 && now_ms < items[item].end_ms;
	/* "play from here": the song is on its way there, do not look back meanwhile */
	if (browsed < 0 && focus >= 0 && item != focus && left_browse && SDL_GetTicks() - left_browse < LEAVE_MS) {
		*sung = false;
		return focus;
	}
	return chosen >= 0 ? chosen : item >= 0 ? item
											: 0;
}

int LyricsStage_line(void) {
	for (int item = focus < item_count ? focus : -1; item >= 0; item--)
		if (items[item].line >= 0)
			return items[item].line;
	return 0;
}

bool LyricsStage_needsRefresh(int position_ms, bool playing) {
	if (!placed)
		return false;
	if (version != Lyrics_getVersion() || layout_due || moving)
		return true;
	if (item_count == 0)
		return false;
	now_ms = position_ms;
	bool sung;
	if (wanted_focus(&sung) != focus || sung != singing)
		return true;
	/* the dots breathe; a page that drifts has a frame for every pixel */
	return playing && singing && (items[focus].line < 0 || drift() != drifted);
}

void LyricsStage_render(int position_ms, bool playing) {
	if (!placed)
		return;
	(void)playing;
	if (!rows_ready || version != Lyrics_getVersion()) {
		free_rows();
		load_items();
		shown = 0.0f;
		moving = false;
		if (item_count == 0) {
			UISprites_hide(list_sprites);
			return;
		}
	}
	if (item_count == 0)
		return;
	const uint32_t tick = Screen_frameTime();
	const float dt = !ticking ? 0.016f : fminf(0.05f, (float)(tick - last_tick) / 1000.0f);
	last_tick = tick;
	ticking = true;
	now_ms = position_ms;

	bool sung;
	const int next = wanted_focus(&sung), last = focus;
	const bool still = Settings_get(SET_STILL);
	const bool sang = singing;
	singing = sung;
	if (next != last || layout_due) {
		Row* sung_out = sang && browsed < 0 && !untimed ? row_of(last) : NULL;
		if (sung_out)
			sung_out->light = 1.0f; /* it fades from there, however far the light had come */
		focus = next;
		/* A step or two is a glide. After a jump the page is simply there. */
		int away = 0;
		for (int i = next < last ? next : last; last >= 0 && i < (next < last ? last : next); i++)
			away += items[i].line >= 0;
		const bool cut = last < 0 || away > 3 || still;
		if (cut && last >= 0)
			shown = still ? 1.0f : 0.25f;
		lay_out(next >= last ? 1 : -1, cut);
	}
	shown = still ? 1.0f : fminf(1.0f, shown + dt / 0.28f);
	moving = shown < 1.0f;
	bool glides = moving; /* lines change places: that is over in a moment. The light over the words goes on while somebody sings */

	/* The lines are painted from the middle outwards, two a frame: they come in one
	 * after the other, and no frame has to make all of them. */
	int budget = 2;
	for (int away = 0; away < ROWS && budget > 0; away++)
		for (int way = -1; way <= (away ? 1 : -1); way += 2) {
			Row* row = row_of(focus + away * way);
			if (row && !row->text && items[row->item].line >= 0 && budget > 0) {
				paint(row);
				budget--;
				moving = true;
			}
		}

	const float ease = still ? 1.0f : 1.0f - expf(-dt / 0.13f);
	drifted = drift();
	for (int i = 0; i < ROWS; i++) {
		Row* row = &rows[i];
		if (row->item < 0)
			continue;
		if (still)
			row->y = row->goal - (float)drifted;
		else {
			const float before = row->y;
			glides = move_row(row, dt) || glides;
			if (row->item == focus) /* the record goes with the lines: as far as they come round, and at rest when they are */
				turned += (row->y - before) / (float)(rim > 0 ? rim : 1);
		}
		float goal = light_goal(row->item);
		if (row->text && row->item == focus && singing && browsed < 0 && !untimed && !is_through(row)) {
			goal = NOT_YET; /* the light passes over it (list_line) */
			moving = true;
		} else if (row->text && row->item == focus && singing && browsed < 0 && !untimed) {
			row->light = 1.0f;
		}
		if (items[row->item].line < 0 || row->text)
			row->light += (goal - row->light) * ease;
		moving = moving || fabsf(goal - row->light) > 0.012f;
	}
	moving = moving || glides;
	const float bar_goal = browsed >= 0 ? 1.0f : 0.0f;
	bar_light += (bar_goal - bar_light) * ease;
	moving = moving || fabsf(bar_goal - bar_light) > 0.012f;
	if (glides)
		Pace_stayFast(120);
	UISprites_show(list_sprites, UI_SPRITES_PLAYER);
}

void LyricsStage_clear(void) {
	if (!placed && !items && !dot)
		return;
	UISprites_hide(list_sprites);
	free_rows();
	free(items);
	items = NULL;
	item_count = 0;
	version = UINT64_MAX;
	placed = false;
	ticking = false;
	moving = false;
	browsed = -1;
	bar_light = 0.0f;
	shown = 0.0f;
	drop(&dot);
	for (int i = 0; i < BARS; i++)
		drop(&bars[i]);
}
