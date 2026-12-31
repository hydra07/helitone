#include "typing_page.h"

#include <stdio.h>
#include <string.h>

#include "platform/platform.h"
#include "page.h"
#include "nxapi/suggest.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_typing.h"

static int youtube_lines(const char* words, const char** lines, int most) {
	const char* const* have;
	const int count = NxSuggest_lines(&have);
	(void)words;
	for (int i = 0; i < count && i < most; i++)
		lines[i] = have[i];
	return count < most ? count : most;
}

static bool youtube_changed(void) {
	return NxSuggest_tick(UITyping_words(), SDL_GetTicks());
}

const TypingOffers TypingPage_youtube = {youtube_lines, youtube_changed, NULL};

static void offer(const TypingOffers* offers) {
	const char* lines[UI_TYPING_OFFERS];
	const int count = UITyping_words()[0] ? offers->lines(UITyping_words(), lines, UI_TYPING_OFFERS) : 0;
	UITyping_offerThings(lines, count, count && offers->things ? offers->things() : 0);
}

/* Until it is typed or left. The words, or NULL */
static char* run(SDL_Surface* screen, const char* title, const TypingOffers* offers) {
	bool dirty = true, others = false;
	StatusSign show_setting = STATUS_NONE;
	while (1) {
		Keys_poll();
		const PageInput global = Page_input(screen, &show_setting, 0, NULL, 0, false);
		dirty |= global.dirty;
		if (global.leave)
			return NULL; /* the page before is told the same */
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}
		const UITypingEvent event = UITyping_input(&dirty);
		if (event == UI_TYPING_DONE)
			return strdup(UITyping_words());
		if (event == UI_TYPING_LEFT)
			return NULL;
		/* YouTube's come later, and until then those for the words before may do */
		others |= offers && offers->changed && offers->changed();
		others |= event == UI_TYPING_CHANGED && offers && offers != &TypingPage_youtube;
		if (others && !UITyping_isChoosing()) {
			others = false;
			offer(offers);
			dirty = true;
		}
		Page_tend(&dirty, &show_setting);
		if (UIApp_pageTransitionNeedsRender())
			dirty = true;
		if (dirty && !Dark_is()) {
			dirty = false;
			UIApp_beginPage(screen, title, show_setting);
			UITyping_render(screen);
			UIApp_presentFrame(screen);
		}
		Page_wait();
	}
}

char* TypingPage_run(SDL_Surface* screen, const TypingWish* wish) {
	char path[256], country[8] = "";
	snprintf(path, sizeof(path), APP_DATA "/%s", wish->keep);
	UITyping_open(wish->words, path);
	if (!Country_code(country, sizeof(country)))
		snprintf(country, sizeof(country), "US");
	(wish->music ? NxSuggest_openMusic : NxSuggest_open)(UILanguage_chosen()[0] ? UILanguage_chosen() : UILanguage_ofCountry(country), country);
	char* found = run(screen, wish->title, wish->offers);
	NxSuggest_close();
	return found;
}

char* TypingPage_name(SDL_Surface* screen, const char* title, const char* now) {
	UITyping_openName(now);
	return run(screen, title, NULL);
}
