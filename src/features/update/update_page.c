#include "update_page.h"

#include <stdio.h>
#include <string.h>

#include "update.h"
#include "nxui/app/ui_action_sheet.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_media_rows.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_text_fit.h"
#include "nxui/app/ui_tokens.h"

#define LINES_MOST 200

static struct {
	StatusSign sign;
	char text[8000];
	const char* lines[LINES_MOST];
	int count, first, width;
	char of[24]; /* the version that they are about */
	UpdateState shown;
	int percent;
} at;

// ------------------------------------------------------------------ what is new, as a page to read

/* Without the marks of Markdown, and of a link only its words: "- **More** [here](https://...)" */
static void plain_words(const char* from, size_t length, char* out, size_t size) {
	size_t n = 0;
	for (size_t i = 0; i < length && n + 1 < size; i++) {
		if (from[i] == '*' || from[i] == '`' || from[i] == '[')
			continue;
		if (from[i] == ']') {
			const char* end = i + 1 < length && from[i + 1] == '(' ? memchr(from + i, ')', length - i) : NULL;
			i = end ? (size_t)(end - from) : i;
			continue;
		}
		out[n++] = from[i];
	}
	out[n] = '\0';
}

static void add_line(size_t* used, char kind, const char* words, size_t length) {
	if (at.count == LINES_MOST || *used + length + 2 > sizeof(at.text))
		return;
	char* line = at.text + *used;
	*used += (size_t)snprintf(line, sizeof(at.text) - *used, "%s%.*s", kind == '#' ? "#" : "", (int)length, words) + 1;
	at.lines[at.count++] = line;
}

/* As many lines as it needs, cut between words. Those of a point begin where its words do, not under its dot: with spaces that the page keeps. */
#define SET_IN "\xC2\xA0\xC2\xA0\xC2\xA0"
static void add_words(size_t* used, const char* words, bool point) {
	char fitted[512], line[600];
	int in = 0;
	bool first = true;
	if (point)
		Text_measure(font.small, SET_IN, &in, NULL);
	while (*words) {
		size_t cut = UITextFit_prefix(font.small, words, at.width - in, "", fitted, sizeof(fitted));
		const size_t whole = strlen(words);
		if (cut < whole)
			for (size_t k = cut; k > 0; k--)
				if (words[k] == ' ') {
					cut = k;
					break;
				}
		cut = cut ? cut : whole;
		snprintf(line, sizeof(line), "%s%.*s", !point ? "" : first ? "\xE2\x80\xA2\xC2\xA0"
																   : SET_IN,
				 (int)cut, words);
		add_line(used, 0, line, strlen(line));
		first = false;
		words += cut;
		words += strspn(words, " ");
	}
}

/* The headings and what stands under them in points; the rest (how to install it, sums) is for the page on the net. */
static void lay_out(const Release* r, int width) {
	char words[1024], line[64];
	size_t used = 0;
	bool open = false, points = false;
	if (strcmp(at.of, r->version) == 0 && at.width == width)
		return;
	snprintf(at.of, sizeof(at.of), "%s", r->version);
	at.width = width;
	at.count = at.first = 0;
	snprintf(line, sizeof(line), T("Version %s, %.1f MB"), r->version, (double)r->size / 1e6);
	add_line(&used, '#', line, strlen(line));
	char point[1024] = "";
	for (const char* from = r->news; *from;) {
		const size_t length = strcspn(from, "\r\n");
		const char* text = from + strspn(from, " ");
		const size_t left = length - (size_t)(text - from);
		const bool starts = left > 2 && (strncmp(text, "- ", 2) == 0 || strncmp(text, "* ", 2) == 0);
		/* a point goes on in lines that are set in */
		if (open && !starts && left && text > from) {
			plain_words(text, left, words, sizeof(words));
			snprintf(point + strlen(point), sizeof(point) - strlen(point), " %s", words);
		} else {
			if (open)
				add_words(&used, point, true);
			open = starts;
			if (starts) {
				plain_words(text + 2, left - 2, words, sizeof(words));
				snprintf(point, sizeof(point), "%s", words);
				points = true;
			}
		}
		from += length;
		from += strspn(from, "\r\n");
	}
	if (open)
		add_words(&used, point, true);
	if (!points)
		add_words(&used, T("What is new is on its page on GitHub"), false);
}

// ------------------------------------------------------------------ the page

static void show(SDL_Surface* screen) {
	char text[96], title[96];
	const Release* r = Update_release();
	const UpdateState state = Update_state();
	at.shown = state;
	at.percent = Update_percent();
	UIApp_beginPage(screen, N_("Update"), at.sign);
	switch (state) {
	case UPDATE_UNKNOWN:
	case UPDATE_ASKS:
		UIKit_renderEmptyPage(screen, UI_GLYPH_DOWNLOAD, "Asking for the newest version", NULL, (char*[]){"B", "BACK", NULL});
		break;
	case UPDATE_NEWEST:
		snprintf(text, sizeof(text), T("This is version %s"), APP_VERSION);
		UIKit_renderEmptyPage(screen, UI_GLYPH_DOWNLOAD, "There is nothing newer", text, (char*[]){"B", "BACK", "A", "ASK AGAIN", NULL});
		break;
	case UPDATE_NO_ANSWER:
		UIKit_renderEmptyPage(screen, UI_GLYPH_DOWNLOAD, State_now().online ? "There was no answer" : "There is no network", State_now().online ? "The net may be slow just now" : NULL,
							  (char*[]){"B", "BACK", "A", "TRY AGAIN", NULL});
		break;
	case UPDATE_READY:
		snprintf(text, sizeof(text), T("Version %s is ready"), r->version);
		UIKit_renderEmptyPage(screen, UI_GLYPH_DOWNLOAD, text, "It starts now, or the next time you open the app", (char*[]){"B", "LATER", "A", "START IT", NULL});
		break;
	default:
		lay_out(r, screen->w - (DP(DP_EDGE) + UI_ROW_INSET) * 2);
		UIApp_renderTextPage(screen, at.lines, at.count, &at.first, (char*[]){"B", "BACK", "UP/DOWN", "READ", "A", "DOWNLOAD", NULL});
		break;
	}
	if (state == UPDATE_COMES) {
		snprintf(title, sizeof(title), T("Version %s is coming"), r->version);
		snprintf(text, sizeof(text), "%d %%", at.percent);
		UIDialog_showBusy(screen, title, text, true);
	}
	UIApp_presentFrame(screen);
}

/* Something went wrong: it is said once, and what is new is there again. */
static void tell_trouble(SDL_Surface* screen, UpdateState before) {
	const UpdateState now = Update_state();
	if (before != UPDATE_COMES || now == before)
		return;
	if (now == UPDATE_BROKEN)
		UIKit_notice(screen, "It did not come whole. Try again");
	else if (now == UPDATE_NO_ROOM)
		UIKit_notice(screen, "There is no room for it on the card");
}

PageEnd UpdatePage_run(SDL_Surface* screen) {
	bool dirty = true;
	memset(&at, 0, sizeof(at));
	if (Update_state() != UPDATE_COMES && Update_state() != UPDATE_READY)
		Update_ask();
	while (1) {
		Keys_poll();
		const PageInput global = Page_input(screen, &at.sign, 0, NULL, 0, false);
		dirty |= global.dirty;
		if (global.leave)
			return PAGE_QUIT;
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}
		const UpdateState state = Update_state();
		if (Keys_wentDown(KEYS_B)) {
			if (state != UPDATE_COMES)
				return PAGE_BACK;
			Update_stop();
			dirty = true;
		} else if (Keys_wentDown(KEYS_A)) {
			if (state == UPDATE_READY) {
				Update_startAgain();
				return PAGE_QUIT;
			}
			if (state == UPDATE_THERE || state == UPDATE_BROKEN || state == UPDATE_NO_ROOM)
				Update_fetch();
			else if (state != UPDATE_COMES && state != UPDATE_ASKS)
				Update_ask();
			dirty = true;
		} else if (state != UPDATE_COMES && Keys_repeats(KEYS_UP | KEYS_DOWN)) {
			at.first += Keys_isDown(KEYS_DOWN) ? 1 : -1;
			dirty = true;
		}
		const UpdateState before = Update_state();
		Page_tend(&dirty, &at.sign);
		tell_trouble(screen, before);
		dirty |= Update_state() != at.shown || (Update_state() == UPDATE_COMES && Update_percent() != at.percent);
		if ((dirty || UIApp_pageTransitionNeedsRender()) && !Dark_is()) {
			dirty = false;
			show(screen);
		}
		Page_wait();
	}
}
