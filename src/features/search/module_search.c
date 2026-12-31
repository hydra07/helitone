#include "module_search.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "covers.h"
#include "downloader.h"
#include "folder_page.h"
#include "local_play.h"
#include "song_page.h"
#include "online.h"
#include "online_rows.h"
#include "online_song.h"
#include "song_search.h"
#include "thumbs.h"
#include "typing_page.h"
#include "ui_app_theme.h"
#include "nxapi/suggest.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_media_rows.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_typing.h"

#define MUSIC CARD_PATH "/Music"
#define CARD_OFFERS 3
#define HEARD_OFFERS 2
#define NET_OFFERS 4 /* the rest of the lines are words */
#define FAR_ENOUGH 6 /* UITyping_far, of one that was heard: not only somewhere inside of two words */

static const char* const tabs[SEARCH_GROUPS] = {[SEARCH_CARD] = N_("On the Card"), [SEARCH_ONLINE] = N_("Online"), [SEARCH_CLOUD] = "SoundCloud"};

typedef struct {
	int selected, first;
} Place;

/* Of YouTube two questions at once, and what came of them in one list: the songs are waited for, so that nothing moves away
 * under the one that is chosen; the others come after them. Of SoundCloud there is one. */
typedef struct {
	Job* asked[2];
	OnlineItem* items;
	int count;
	bool known[2], silent; /* silent: nobody answered ... */
	bool offline;		   /* ... for there is no network */
} Net;

static struct {
	char* words;
	SearchGroup group;
	Place places[SEARCH_GROUPS];
	int *card, card_count;
	Net online, cloud;
	bool card_known, card_fits, dirty;
	bool for_player, chosen; /* SearchModule_runFor, and one was */
	StatusSign show_setting;
	char toast[128];
	uint32_t toast_since;
} at;

static void say(const char* text) {
	snprintf(at.toast, sizeof(at.toast), "%s", text);
	at.toast_since = SDL_GetTicks();
	at.dirty = true;
}

/* ------------------------------------------------------------- the words */

/* What is offered while they are typed: songs on the card, songs heard from the net before, and what YouTube Music has for them. A song that is
 * taken is played, and nobody has to look for it a second time on the next page. */
static struct {
	char line[300];
	bool card;		 /* its path is a file */
	OnlineItem song; /* path "": they are words to look for */
} offered[UI_TYPING_OFFERS];
static int offered_count;

static void fold_line(const char* line, char* plain, size_t size) {
	UITyping_fold(line, plain, size);
}

static void line_of(const OnlineItem* item, char* line, size_t size) {
	snprintf(line, size, "%s%s%s", item->title, item->singer[0] ? UIKit_META_SEP : "", item->singer);
}

/* False: it is there already, or it is what was typed. */
static bool offer_one(const char* line, const char* typed, const OnlineItem* song, bool card) {
	char plain[300], other[300];
	fold_line(line, plain, sizeof(plain));
	if (offered_count >= UI_TYPING_OFFERS || (!song && strcmp(plain, typed) == 0))
		return false;
	for (int i = 0; i < offered_count; i++) {
		fold_line(offered[i].line, other, sizeof(other));
		if (!offered[i].song.path[0] == !song && strcmp(plain, other) == 0)
			return false;
	}
	snprintf(offered[offered_count].line, sizeof(offered[0].line), "%s", line);
	offered[offered_count].card = card;
	offered[offered_count].song = song ? *song : (OnlineItem){0};
	offered_count++;
	return true;
}

static void offer_heard(const char* typed) {
	const OnlineItem* items;
	const int count = Online_recent(&items);
	char line[340], plain[340];
	for (int far = 0, found = 0; far <= FAR_ENOUGH && found < HEARD_OFFERS; far++)
		for (int i = 0; i < count && found < HEARD_OFFERS; i++) {
			line_of(&items[i], line, sizeof(line));
			fold_line(line, plain, sizeof(plain));
			if (UITyping_far(plain, typed, false) == far)
				found += offer_one(line, typed, &items[i], false);
		}
}

static void offer_net(const char* typed) {
	const YtOffer* offers;
	const int count = NxSuggest_offers(&offers);
	int songs = 0;
	for (int i = 0; i < count; i++) {
		OnlineItem song = {0};
		char line[300];
		if (offers[i].id[0] && (songs == NET_OFFERS || !OnlineSong_path(song.path, sizeof(song.path), offers[i].id, offers[i].name, offers[i].singer, true)))
			continue;
		snprintf(song.title, sizeof(song.title), "%s", offers[i].name);
		snprintf(song.singer, sizeof(song.singer), "%s", offers[i].singer);
		line_of(&song, line, sizeof(line));
		songs += offer_one(line, typed, offers[i].id[0] ? &song : NULL, false) && offers[i].id[0];
	}
}

static bool is_guess(const char* line, const char* typed) {
	char plain[340];
	fold_line(line, plain, sizeof(plain));
	return !strchr(typed, ' ') && UITyping_far(plain, typed, true) >= UI_TYPING_INSIDE;
}

static int offer(const char* words, const char** lines, int most) {
	const char *card_lines[CARD_OFFERS], *paths[CARD_OFFERS];
	char typed[UI_TYPING_MOST * 2];
	const int card = SongSearch_offer(words, card_lines, paths, CARD_OFFERS);
	fold_line(words, typed, sizeof(typed));
	offered_count = 0;
	for (int guess = 0; guess < 2; guess++) { /* those of the card come first, but for the ones that only have the letters somewhere */
		for (int i = 0; i < card; i++) {
			OnlineItem song = {0};
			snprintf(song.path, sizeof(song.path), "%s", paths[i]);
			if (is_guess(card_lines[i], typed) == guess)
				(void)offer_one(card_lines[i], typed, &song, true);
		}
		if (!guess) {
			offer_heard(typed);
			offer_net(typed);
		}
	}
	for (int i = 0; i < offered_count && i < most; i++)
		lines[i] = offered[i].line;
	return offered_count < most ? offered_count : most;
}

static unsigned offered_songs(void) {
	unsigned songs = 0;
	for (int i = 0; i < offered_count; i++)
		songs |= (unsigned)(offered[i].song.path[0] != '\0') << i;
	return songs;
}

static bool offers_others(void) {
	const bool card = SongSearch_changed(), net = TypingPage_youtube.changed();
	return card || net;
}

/* The song that was taken, from the lines of now or from those of another day, which are kept as they were. False: they are words. */
static bool taken(const char* typed, OnlineItem* song, bool* card) {
	const int line = UITyping_taken();
	const OnlineItem* items;
	char heard[340];
	if (line >= 0 && line < offered_count) {
		*song = offered[line].song;
		*card = offered[line].card;
		return song->path[0] != '\0';
	}
	const char* path = SongSearch_chosen(typed);
	*card = path != NULL;
	*song = (OnlineItem){0};
	if (path)
		snprintf(song->path, sizeof(song->path), "%s", path);
	for (int i = 0, count = Online_recent(&items); i < count && !song->path[0]; i++) {
		line_of(&items[i], heard, sizeof(heard));
		if (items[i].singer[0] && strncmp(heard, typed, UI_TYPING_MOST - 4) == 0)
			*song = items[i];
	}
	return song->path[0] != '\0';
}

static void forget_net(Net* net) {
	Job_leave(&net->asked[0]);
	Job_leave(&net->asked[1]);
	free(net->items);
	memset(net, 0, sizeof(*net));
}

static void forget_answers(void) {
	forget_net(&at.online);
	forget_net(&at.cloud);
	memset(at.places, 0, sizeof(at.places));
	at.card_count = 0;
	at.card_known = false;
}

typedef enum { TYPED_NOTHING, /* it was left */
			   TYPED_WORDS,
			   TYPED_SONG } Typed;

static Typed ask_words(SDL_Surface* screen, OnlineItem* song, bool* card) {
	static const TypingOffers offers = {offer, offers_others, offered_songs};
	char* typed = TypingPage_run(screen, &(TypingWish){.title = N_("Search"), .words = at.words, .keep = "searches-music", .offers = &offers, .music = true});
	at.dirty = true;
	if (!typed)
		return TYPED_NOTHING;
	if (taken(typed, song, card)) { /* what was found before stays as it is */
		free(typed);
		return TYPED_SONG;
	}
	free(at.words);
	at.words = typed;
	forget_answers();
	return TYPED_WORDS;
}

/* ------------------------------------------------------------- what was found */

static bool is_asked(const Net* net) {
	return net->asked[0] || net->asked[1];
}

static void ask_net(Net* net) {
	if (is_asked(net) || net->known[0] || net->silent)
		return;
	net->asked[0] = Online_ask(net == &at.cloud ? ONLINE_CLOUD : ONLINE_SONGS, at.words);
	net->asked[1] = net == &at.cloud ? NULL : Online_ask(ONLINE_OTHERS, at.words);
	Thumbs_retry();
}

static void add_online(Net* net, const OnlineAnswer* answer) {
	OnlineItem* items = realloc(net->items, sizeof(*items) * (size_t)(net->count + answer->count + 1));
	if (!items)
		return;
	net->items = items;
	for (int i = 0; i < answer->count; i++) {
		char id[ONLINE_SONG_ID], other[ONLINE_SONG_ID];
		bool known = !OnlineSong_id(answer->items[i].path, id);
		for (int j = 0; j < net->count && !known; j++)
			known = OnlineSong_id(items[j].path, other) && strcmp(id, other) == 0;
		if (!known)
			items[net->count++] = answer->items[i];
	}
}

static bool take_from(Net* net) {
	bool news = false;
	for (int i = 0; i < 2; i++) {
		if (!Job_done(net->asked[i]) || (i == 1 && net->asked[0]))
			continue;
		OnlineAnswer* answer = Job_take(&net->asked[i]);
		add_online(net, answer);
		net->known[i] = answer->answered;
		Online_drop(answer);
		news = true;
	}
	if (news && !is_asked(net) && !net->known[0] && !net->known[1]) {
		net->silent = true;
		net->offline = !State_isOnline(); /* asks a program of the system: not for every frame */
	}
	return news;
}

static bool take_answers(void) {
	bool news = take_from(&at.online);
	news |= take_from(&at.cloud);
	if (at.online.silent && !at.online.offline)
		ask_net(&at.cloud); /* what it has stands there instead (net_of) */
	const bool others = SongSearch_changed();
	if (others || !at.card_known) { /* maybe not all of them yet, but at once */
		at.card_count = SongSearch_find(at.words, &at.card);
		at.card_fits = at.card_count > 0 && SongSearch_fitsWell(at.card[0], at.words);
		at.card_known = news = true;
	}
	return news;
}

/* What is shown there: where YouTube does not answer, SoundCloud's songs, or it was looked for in vain */
static Net* net_of(SearchGroup group) {
	return group == SEARCH_CLOUD || (at.online.silent && !at.online.offline && !at.cloud.silent) ? &at.cloud : &at.online;
}

static int count_of(SearchGroup group) {
	return group == SEARCH_CARD ? at.card_count : net_of(group)->count;
}

static const OnlineItem* online_item(void) {
	const Place* p = &at.places[at.group];
	return at.group != SEARCH_CARD && p->selected < count_of(at.group) ? &net_of(at.group)->items[p->selected] : NULL;
}

static void show_row(void* unused, int i, UIMediaRow* row) {
	(void)unused;
	if (at.group == SEARCH_CARD)
		SongSearch_row(at.card[i], row);
	else
		OnlineRows_row(&net_of(at.group)->items[i], row);
}

static void render(SDL_Surface* screen) {
	Place* p = &at.places[at.group];
	UIApp_beginPage(screen, tabs[at.group], at.show_setting);
	UIKit_renderToast(screen, at.toast, at.toast_since);
	const int count = count_of(at.group);
	const Net* net = net_of(at.group);
	if (count) {
		const OnlineItem* item = online_item();
		const UIMediaList list = {.id = &at.places[at.group], .count = count, .selected = p->selected, .first = &p->first, .row = show_row, .hints = item ? OnlineRows_hints(item->path, "NEW SEARCH") : (char*[]){"B", "BACK", "Y", "NEW SEARCH", "A", "PLAY", NULL}};
		UIApp_renderMediaList(screen, &list);
	} else if (at.group == SEARCH_CARD ? SongSearch_isLooking() : is_asked(net)) {
		UIKit_renderSkeleton(screen, UIKit_contentTop(), screen->h - UIKit_hintStripHeight(), DP(DP_PILL) * 3 / 2, true, true);
		UIKit_renderHintStrip(screen, (char*[]){"B", "BACK", "Y", "NEW SEARCH", NULL});
	} else if (at.group == SEARCH_CARD || net->known[0] || net->known[1])
		UIKit_renderEmptyPage(screen, UI_GLYPH_SEARCH, "Nothing was found", at.group == SEARCH_CARD ? "Songs are looked for by the names of their files and folders" : "Other words may help", (char*[]){"B", "BACK", "Y", "NEW SEARCH", NULL});
	else
		UIKit_renderEmptyPage(screen, UI_GLYPH_SEARCH, net->offline ? "There is no network" : "There was no answer",
							  net->offline ? "Songs on the card are found without one" : "The net may be slow just now", (char*[]){"B", "BACK", "Y", "NEW SEARCH", "A", "TRY AGAIN", NULL});
}

/* ------------------------------------------------------------- the page */

static PageEnd play(SDL_Surface* screen, const char* card_song, const OnlineItem* item) {
	const UIAppTabs before = UIApp_headerTabs();
	PageEnd reason;
	if (at.for_player) {
		if (!card_song)
			Online_played(item);
		at.chosen = card_song ? LocalPlay_song(card_song) : LocalPlay_online(item->path, 0);
		const char* why = LocalPlay_takeFailure();
		if (why && !at.chosen)
			say(why);
		at.dirty = true;
		return PAGE_BACK;
	}
	if (card_song) {
		char path[512]; /* the player leads to a search of its own, and then there is another list of songs */
		snprintf(path, sizeof(path), "%s", card_song);
		reason = LocalPlay_song(path) ? SongPage_run(screen) : PAGE_BACK;
		FolderPage_show(path); /* the library is where the song is then */
	} else {
		Online_played(item);
		reason = LocalPlay_online(item->path, 0) ? SongPage_run(screen) : PAGE_BACK;
	}
	UIApp_setHeaderTabs(before.labels, before.count, before.active);
	const char* failed = LocalPlay_takeFailure();
	if (failed)
		say(failed);
	at.dirty = true;
	return reason;
}

static void go_to(SearchGroup group) {
	at.group = group;
	UIApp_setHeaderTabs(tabs, SEARCH_GROUPS, group);
	if (group != SEARCH_CARD)
		ask_net(group == SEARCH_CLOUD ? &at.cloud : &at.online);
	at.dirty = true;
}

static PageEnd run(SDL_Surface* screen, SearchGroup first, const char* words) {
	bool chosen = false; /* the group: by hand, or by what was found */
	SongSearch_begin(MUSIC);
	(void)Downloader_init();
	forget_answers();
	at.show_setting = STATUS_NONE;
	at.toast[0] = '\0';
	OnlineItem song;
	bool card;
	free(at.words); /* those of the last time are offered, and need not be deleted */
	at.words = words ? strdup(words) : NULL;
	const Typed typed = words ? TYPED_WORDS : ask_words(screen, &song, &card);
	if (typed != TYPED_WORDS)
		return typed == TYPED_SONG ? play(screen, card ? song.path : NULL, &song) : PAGE_BACK;
	go_to(first);

	while (!at.chosen) {
		Keys_poll();
		const OnlineItem* item = online_item();
		MenuItem items[8];
		int count = 0;
		if (item)
			OnlineRows_menu(item->path, items, &count, 7);
		Page_addChoice(items, &count, "Quit App", CHOICE_QUIT);
		const PageInput global = Page_input(screen, &at.show_setting, 0, items, count, false);
		at.dirty |= global.dirty;
		if (global.leave)
			return PAGE_QUIT;
		const char* news = NULL;
		if (item && OnlineRows_chosen(screen, item->path, global.chosen, &news)) {
			at.dirty = true;
			if (news)
				say(news);
			continue;
		}
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}

		at.dirty |= take_answers();
		if (!chosen && at.group == SEARCH_CARD && at.card_known && !at.card_fits && !SongSearch_isLooking()) {
			chosen = true; /* there is nothing on the card, or only guesses: then from the net */
			if (State_isOnline())
				go_to(SEARCH_ONLINE);
		}
		Place* p = &at.places[at.group];
		const int here = count_of(at.group), step = Page_tabStep();
		if (p->selected >= here)
			p->selected = here > 0 ? here - 1 : 0;
		if (step) {
			chosen = true;
			go_to((SearchGroup)((at.group + SEARCH_GROUPS + step) % SEARCH_GROUPS));
		} else if (UIApp_navigateRows(&p->selected, here)) {
			chosen = at.dirty = true;
		} else if (Keys_wentDown(KEYS_B)) {
			return PAGE_BACK;
		} else if (Keys_wentDown(KEYS_Y)) {
			const Typed now = ask_words(screen, &song, &card);
			if (now == TYPED_WORDS) {
				chosen = false;
				go_to(at.group == SEARCH_CARD ? first : at.group);
			} else if (now == TYPED_SONG && play(screen, card ? song.path : NULL, &song) == PAGE_QUIT)
				return PAGE_QUIT;
		} else if (Keys_wentDown(KEYS_X) && (item = online_item())) {
			news = OnlineRows_keep(item->path);
			if (news)
				say(news);
			at.dirty = true;
		} else if (Keys_wentDown(KEYS_A)) {
			if (!here) {
				Net* net = at.group == SEARCH_CLOUD ? &at.cloud : &at.online;
				if (at.group != SEARCH_CARD && !is_asked(net) && !is_asked(&at.cloud) && Page_goOnline(screen)) {
					forget_net(net);
					forget_net(&at.cloud);
					ask_net(net);
				}
				at.dirty = true;
			} else {
				item = online_item();
				if (play(screen, item ? NULL : SongSearch_path(at.card[p->selected]), item) == PAGE_QUIT)
					return PAGE_QUIT;
			}
		}

		Page_tend(&at.dirty, &at.show_setting);
		Page_tickToast(at.toast, at.toast_since, &at.dirty);
		if (UIApp_pageTransitionNeedsRender() || Thumbs_poll() || OnlineRows_poll())
			at.dirty = true;
		if (at.dirty && !Dark_is()) {
			at.dirty = false;
			render(screen);
			UIApp_presentFrame(screen);
		}
		Page_wait();
	}
	return PAGE_BACK;
}

static PageEnd run_tabs(SDL_Surface* screen, SearchGroup first, const char* words) {
	const UIAppTabs before = UIApp_headerTabs();
	UIApp_clearHeaderTabs();
	const PageEnd reason = run(screen, first, words);
	forget_answers();
	free(at.card);
	at.card = NULL;
	UIApp_setHeaderTabs(before.labels, before.count, before.active);
	return reason;
}

PageEnd SearchModule_run(SDL_Surface* screen, SearchGroup first) {
	return run_tabs(screen, first, NULL);
}

/* The page that led to the player may be this one as well: it is there again as it was. */
PageEnd SearchModule_runFor(SDL_Surface* screen, SearchGroup first, const char* words) {
	const typeof(at) before = at;
	memset(&at, 0, sizeof(at));
	at.for_player = true;
	const PageEnd reason = run_tabs(screen, first, words);
	free(at.words);
	at = before;
	at.card_known = false; /* the list its numbers are from may be another one now */
	at.dirty = true;
	return reason;
}
