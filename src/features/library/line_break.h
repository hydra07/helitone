#ifndef LINE_BREAK_H
#define LINE_BREAK_H

#include <stddef.h>

/* Where a line of a song may be broken, in any language it is sung in: between words; between any two characters where a
 * script writes no spaces, but no row begins with a comma or a small kana nor ends with an opening bracket; Korean only
 * between its words. A word that is wider than the page is cut, never inside a character or before an accent. */
typedef struct {
	int from, to; /* bytes of the text */
} LinePart;

/* How wide so many bytes at `text` are */
typedef int (*LineWidth)(const char* text, size_t length);

/* Into rows no wider than `width`, about as long as each other, rather after a comma than in the middle of a phrase: no word is
 * left alone on a row of its own. Returns how many; where that would be more than `most` (4 is all there can be) the last one
 * goes on past the page. */
int LineBreak_rows(const char* text, int width, LineWidth measure, LinePart* rows, int most);

#endif
