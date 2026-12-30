#include "line_break.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* The best places first */
typedef enum {
	AFTER_SIGN,
	AFTER_WORD,
	ANYWHERE
} Break;

/* What stays whole. `gap` is the space before it. */
typedef struct {
	int from, to, width, gap;
	Break ends;
} Piece;

#define PIECES 160	/* a text of 255 bytes has 128 words at most */
#define ROWS_MOST 4 /* nobody asks for more */

static unsigned letter_at(const char* text, int* next) {
	const unsigned char* p = (const unsigned char*)text + *next;
	const int more = *p < 0xC0 ? 0 : *p < 0xE0 ? 1
								 : *p < 0xF0   ? 2
											   : 3;
	unsigned letter = more ? *p & (0x3Fu >> more) : *p;
	(*next)++;
	for (int i = 0; i < more && (text[*next] & 0xC0) == 0x80; i++)
		letter = letter << 6 | (unsigned char)(text[(*next)++] & 0x3F);
	return letter;
}

static bool in(unsigned letter, const char* set) {
	for (int at = 0; set[at];)
		if (letter_at(set, &at) == letter)
			return true;
	return false;
}

/* Written without spaces: Chinese and Japanese, their signs and wide letters. Korean has spaces. */
static bool stands_alone(unsigned c) {
	return (c >= 0x2E80 && c < 0xA000) || (c >= 0xF900 && c < 0xFB00) || (c >= 0xFE30 && c < 0xFE50) || (c >= 0xFF00 && c < 0xFFA0) || c >= 0x20000;
}

/* A sign after which a phrase is over; and what else may not begin a row */
static bool closes(unsigned c) {
	return in(c, ",.!?;:)]}%\"'’”…—，。、！？；：）」』】》〉〕〗～·｡､｣");
}

static bool clings(unsigned c) {
	return in(c, "ー々〻ヽヾゝゞぁぃぅぇぉっゃゅょゎァィゥェォッャュョヮヵヶ゛゜");
}

static bool is_hiragana(unsigned c) {
	return c >= 0x3041 && c <= 0x309F;
}

static bool opens(unsigned c) {
	return in(c, "([{“‘（「『【《〈〔〖｢");
}

/* Sits on the letter before it: accents, and the vowels and tones of Thai */
static bool sits_on(unsigned c) {
	return (c >= 0x300 && c < 0x370) || c == 0xE31 || (c >= 0xE33 && c <= 0xE3A) || (c >= 0xE45 && c <= 0xE4E) || c == 0x200D || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0x3099 && c <= 0x309A);
}

/* How good a place this is to break the line: between the letters `before` and `after`. In Japanese a phrase mostly ends with
 * hiragana, and the next one begins with something else. */
static Break break_between(unsigned before, unsigned after) {
	return closes(before) ? AFTER_SIGN : after == ' ' || (is_hiragana(before) && !is_hiragana(after)) ? AFTER_WORD
																									  : ANYWHERE;
}

/* The end of the piece that begins at `from` */
static int piece_end(const char* text, int from) {
	int at = from;
	unsigned before = letter_at(text, &at);
	while (text[at] && text[at] != ' ') {
		int next = at;
		const unsigned c = letter_at(text, &next);
		const bool may = (stands_alone(before) || stands_alone(c)) && !closes(c) && !clings(c) && !opens(before) && !sits_on(c);
		if (may)
			break;
		before = c;
		at = next;
	}
	return at;
}

/* As many letters of [from, to) as fit, at least one */
static int fitting(const char* text, int from, int to, int width, LineWidth measure) {
	int fits = 0;
	for (int at = from; at < to;) {
		(void)letter_at(text, &at);
		int next = at;
		if (at < to && sits_on(letter_at(text, &next)))
			continue;
		if (fits && measure(text + from, (size_t)(at - from)) > width)
			break;
		fits = at;
	}
	return fits ? fits : to;
}

static int into_pieces(const char* text, int width, LineWidth measure, Piece pieces[PIECES]) {
	const int space = measure("n n", 3) - measure("nn", 2);
	int count = 0, gap = 0;
	for (int at = 0; text[at] && count < PIECES;) {
		if (text[at] == ' ') {
			gap = count ? space : 0;
			at++;
			continue;
		}
		int to = piece_end(text, at);
		int wide = measure(text + at, (size_t)(to - at));
		if (wide > width) {
			to = fitting(text, at, to, width, measure);
			wide = measure(text + at, (size_t)(to - at));
		}
		int last = to - 1, next = to;
		while (last > at && (text[last] & 0xC0) == 0x80)
			last--;
		pieces[count++] = (Piece){at, to, wide, gap, break_between(letter_at(text, &last), text[to] ? letter_at(text, &next) : ' ')};
		gap = 0;
		at = to;
	}
	return count;
}

/* How many rows it takes at least */
static int rows_needed(const Piece* pieces, int count, int width) {
	int n = 0, filled = 0;
	for (int i = 0; i < count; i++) {
		const int more = pieces[i].gap + pieces[i].width;
		if (n == 0 || filled + more > width) {
			n++;
			filled = pieces[i].width;
		} else {
			filled += more;
		}
	}
	return n;
}

/* Into exactly `n` rows. Rows as long as each other are best, and a break after a comma is worth some difference; `best[i]` is
 * what the first i pieces cost in the rows so far, `came[r][i]` where the last of those rows begins. */
static void set_rows(const Piece* pieces, int count, int width, LinePart* rows, int n) {
	int64_t best[PIECES + 1], next[PIECES + 1];
	uint8_t came[ROWS_MOST][PIECES + 1];
	const int64_t whole = (int64_t)width * width, cost[] = {[AFTER_SIGN] = 0, [AFTER_WORD] = whole / 40, [ANYWHERE] = whole / 8};
	for (int i = 0; i <= count; i++)
		best[i] = i ? INT64_MAX : 0;
	for (int r = 0; r < n; r++) {
		for (int to = 0; to <= count; to++) {
			next[to] = INT64_MAX;
			int64_t filled = 0;
			for (int from = to - 1; from >= 0; from--) {
				filled += pieces[from].width;
				if (filled > width && from < to - 1)
					break;
				const int64_t all = best[from] == INT64_MAX ? INT64_MAX : best[from] + filled * filled + (to < count ? cost[pieces[to - 1].ends] : 0);
				if (all < next[to]) {
					next[to] = all;
					came[r][to] = (uint8_t)from;
				}
				filled += pieces[from].gap;
			}
		}
		memcpy(best, next, sizeof(best));
	}
	for (int r = n - 1, to = count; r >= 0; r--) {
		const int from = came[r][to];
		rows[r] = (LinePart){pieces[from].from, pieces[to - 1].to};
		to = from;
	}
}

int LineBreak_rows(const char* text, int width, LineWidth measure, LinePart* rows, int most) {
	Piece pieces[PIECES];
	const int count = into_pieces(text, width, measure, pieces);
	most = most < ROWS_MOST ? most : ROWS_MOST;
	int needed = rows_needed(pieces, count, width);
	if (needed <= 0 || most <= 0)
		return 0;
	if (needed <= most) {
		set_rows(pieces, count, width, rows, needed);
		return needed;
	}
	/* more than there is room for: full rows, and the last one goes on */
	int n = 0, filled = 0;
	for (int i = 0; i < count && n <= most; i++) {
		const int more = pieces[i].gap + pieces[i].width;
		if (n == 0 || (filled + more > width && n < most)) {
			rows[n++] = (LinePart){pieces[i].from, pieces[i].to};
			filled = pieces[i].width;
		} else {
			rows[n - 1].to = pieces[i].to;
			filled += more;
		}
	}
	return n;
}
