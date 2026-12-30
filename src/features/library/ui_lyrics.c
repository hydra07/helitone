#include "ui_lyrics.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "lyrics.h"
#include "page.h"
#include "settings.h"
#include "nxui/app/ui_player_layers.h"
#include "nxui/app/ui_text_fit.h"
#include "nxui/app/ui_sprites.h"

#define TEXT_DP 17
#define MEANING_DP 12 /* the same in another language, under it */
#define ROWS 14		  /* on the page or just outside it */
#define PARTS 3		  /* rows of text one line may take */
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
	bool meaning; /* and one under them */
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
			items[item_count++] = (Item){silent_from, line.start_ms, -1, 0, false};
		items[item_count++] = (Item){line.start_ms, line.end_ms, i, 0, line.meaning[0] != '\0'};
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

static TTF_Font* text_font(void) {
	TTF_Font* face = Text_size(DP(TEXT_DP));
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

static int width_of(const char* text, size_t length) {
	char part[sizeof(((LyricLine*)0)->text)];
	memcpy(part, text, length);
	part[length] = '\0';
	return length ? Text_widthOfPart(text_font(), whole, part) : 0;
}

typedef struct {
	int from, to;
} Part;

/* What a line can be broken between: words, or single characters of a script that
 * writes none. `gap` is the space before it. */
typedef struct {
	int from, to, width, gap;
} Word;

#define WORDS_MAX 96

static int split_words(const char* text, Word words[WORDS_MAX]) {
	whole = text;
	const int space = width_of("n n", 3) - width_of("nn", 2);
	int count = 0, gap = 0;
	for (int at = 0; text[at] && count < WORDS_MAX;) {
		if (text[at] == ' ') {
			gap = space;
			at++;
			continue;
		}
		int to = at;
		while (text[to] && text[to] != ' ') {
			const unsigned char lead = (unsigned char)text[to];
			int next = to + 1;
			while (((unsigned char)text[next] & 0xC0) == 0x80)
				next++;
			const bool alone = lead >= 0xE2 && !(lead == 0xE2 && (unsigned char)text[to + 1] < 0xBA);
			if (alone && to > at)
				break; /* the word before it */
			to = next;
			if (alone)
				break;
		}
		int width = width_of(text + at, (size_t)(to - at));
		while (width > stage.w && to > at + 1) { /* longer than the page: as much as fits */
			char fitted[sizeof(((LyricLine*)0)->text) + 4];
			const int some = (int)UITextFit_prefix(text_font(), text + at, stage.w, "", fitted, sizeof(fitted));
			if (some <= 0 || at + some >= to)
				break;
			to = at + some;
			width = width_of(text + at, (size_t)some);
		}
		words[count++] = (Word){at, to, width, gap};
		gap = 0;
		at = to;
	}
	return count;
}

/* The words into parts no wider than `width`; how many that takes. */
static int fill_parts(const Word* words, int count, int width, Part parts[PARTS]) {
	int n = 0, filled = 0;
	for (int i = 0; i < count; i++) {
		if (n == 0 || filled + words[i].gap + words[i].width > width) {
			if (n < PARTS)
				parts[n] = (Part){words[i].from, words[i].to};
			n++;
			filled = words[i].width;
		} else {
			filled += words[i].gap + words[i].width;
			if (n <= PARTS)
				parts[n - 1].to = words[i].to;
		}
	}
	return n;
}

/* Breaks a line where it has to be broken, into parts of about the same length: no
 * word is left alone on a row of its own. */
static int break_text(const char* text, Part parts[PARTS]) {
	Word words[WORDS_MAX];
	const int count = split_words(text, words);
	const int needed = fill_parts(words, count, stage.w, parts);
	if (needed > 1 && needed <= PARTS) {
		int narrow = stage.w / 3, wide = stage.w;
		while (wide - narrow > 4) {
			const int middle = (narrow + wide) / 2;
			if (fill_parts(words, count, middle, parts) > needed)
				narrow = middle;
			else
				wide = middle;
		}
		(void)fill_parts(words, count, wide, parts);
	}
	return needed < PARTS ? needed : PARTS;
}

static int parts_of(int item) {
	Item* i = &items[item];
	if (i->line >= 0 && i->parts == 0) {
		LyricLine line;
		Part parts[PARTS];
		i->parts = Lyrics_getLine(i->line, &line) ? break_text(line.text, parts) : 0;
		i->parts = i->parts < 1 ? 1 : i->parts;
	}
	return i->parts;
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
	return parts_of(item) * part_height() + (items[item].meaning ? TTF_FontHeight(meaning_font()) : 0);
}

static int gap_after(int item) {
	return height_of(item) > 0 ? DP(10) : 0;
}

static void paint(Row* row) {
	LyricLine line;
	Part parts[PARTS];
	SDL_Surface* rendered[PARTS] = {NULL};
	if (row->text || items[row->item].line < 0 || !Lyrics_getLine(items[row->item].line, &line))
		return;
	row->parts = break_text(line.text, parts);
	int width = 1;
	for (int i = 0; i < row->parts; i++) {
		char text[sizeof(line.text)];
		const int length = parts[i].to - parts[i].from;
		memcpy(text, line.text + parts[i].from, (size_t)length);
		text[length] = '\0';
		rendered[i] = Text_renderPart(text_font(), line.text, text, white);
		row->widths[i] = rendered[i] ? rendered[i]->w : 0;
		width = row->widths[i] > width ? row->widths[i] : width;
	}
	row->text = SDL_CreateRGBSurfaceWithFormat(0, width, part_height() * (row->parts > 0 ? row->parts : 1),
											   32, SDL_PIXELFORMAT_ARGB8888);
	for (int i = 0; i < row->parts; i++)
		if (rendered[i] && row->text) {
			SDL_SetSurfaceBlendMode(rendered[i], SDL_BLENDMODE_NONE);
			SDL_BlitSurface(rendered[i], NULL, row->text, &(SDL_Rect){0, i * part_height(), 0, 0});
		}
	for (int i = 0; i < PARTS; i++)
		SDL_FreeSurface(rendered[i]);
	if (line.meaning[0]) {
		char fitted[sizeof(line.meaning)];
		UITextFit_copy(meaning_font(), line.meaning, stage.w, fitted, sizeof(fitted));
		row->meaning = Text_render(meaning_font(), fitted, white);
	}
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
#define BARS (PARTS * 2)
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

static void add(SDL_Surface* picture, const SDL_Rect* cut, int x, int y, int w, int h, float light) {
	const float alpha = 255.0f * light * shown * strength;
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

static void list_line(const Row* row) {
	const int y = stage.y + (int)lroundf(row->y);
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
static void list_dots(const Row* row) {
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
			stage.y + (int)lroundf(row->y) + DP(8) - d / 2, d, d,
			row->light * (0.28f + 0.72f * smooth(done * 3.0f - (float)i)));
	}
}

static void list_sprites(void) {
	if (!placed || shown <= 0.0f || !items)
		return;
	/* The glass stays where it is and the lines glide under it. */
	if (bar_light > 0.01f && focus >= 0 && items[focus].line >= 0) {
		const int pad = DP(5), h = height_of(focus) + pad * 2;
		SDL_Surface** bar = &bars[parts_of(focus) - 1 + (items[focus].meaning ? PARTS : 0)];
		if (!*bar)
			*bar = rounded(stage.w + pad * 2, h, (float)DP(11), 30.0f, 34.0f);
		if (*bar)
			Gpu_add(Gpu_texture(*bar), NULL, &(SDL_Rect){stage.x - pad, stage.y + anchor() - h / 2, (*bar)->w, h}, (Uint8)(255.0f * bar_light * shown * strength), NULL);
	}
	/* the firmware lets them dissolve towards the edges, as its own lists do */
	Gpu_fadeBegin();
	for (int i = 0; i < ROWS; i++) {
		const Row* row = &rows[i];
		if (row->item < 0 || row->y >= (float)stage.h || row->y + (float)height_of(row->item) <= 0.0f)
			continue;
		if (items[row->item].line < 0)
			list_dots(row);
		else if (row->text)
			list_line(row);
	}
	Gpu_fadeEnd(stage.y, DP(16), stage.y + stage.h, DP(20), false);
}

/* ------------------------------------------------------------- the page's side */

void LyricsStage_place(SDL_Rect area) {
	UIPlayerLayers_registerRelease(LyricsStage_clear);
	if (area.w != stage.w) { /* the lines break elsewhere */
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
	const uint32_t tick = SDL_GetTicks();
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
		else
			glides = move_row(row, dt) || glides;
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
