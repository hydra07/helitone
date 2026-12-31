#include "module_podcast.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "captions.h"
#include "lyrics.h"
#include "player.h"
#include "player_seek.h"
#include "playback/playback_service.h"
#include "show_views.h"
#include "shows.h"
#include "spectrum.h"
#include "thumbs.h"
#include "typing_page.h"
#include "ui_app_theme.h"
#include "over_page.h"
#include "ui_player.h"
#include "nxnet/net_file.h"
#include "nxui/app/ui_action_sheet.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_media_rows.h"
#include "nxui/app/ui_player_layers.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_sprites.h"

#define SAVE_MS 180000 /* and whenever it is paused or left; each time is a write to the card */
#define NEAR_END_S 90  /* what is left of one that broke off and what is only its credits */
#define COMING_MOST 100

typedef enum { PAGE_SHOWS,
			   PAGE_NEW,
			   PAGE_KEPT,
			   PAGE_TABS,
			   PAGE_EPISODES = PAGE_TABS,
			   PAGE_FOUND,
			   PAGE_PLAYING } Page;
static const char* const tabs[PAGE_TABS] = {N_("Shows"), N_("New Episodes"), N_("Downloads")};

enum { CTX_REFRESH = 1,
	   CTX_LEAVE,
	   CTX_PLAYED,
	   CTX_DOWNLOAD,
	   CTX_REMOVE,
	   CTX_GIVE_UP,
	   CTX_POPULAR };

/* Of the pages with episodes; an old list stays until the new one is there. */
typedef struct {
	Job* asked;
	EpisodeList* list;
	int selected, first;
	bool old;
} Episodes;

static struct {
	Page page, back;				   /* back: where the player page and the one of a show lead to */
	int show;						   /* whose episodes are open */
	int shelf;						   /* the place on the shelves */
	Episodes lists[PAGE_EPISODES + 1]; /* by page: new, kept, of a show */
	Episode coming[COMING_MOST];	   /* what is on its way, above those that are kept */
	int coming_count;
	int found, found_first;
	char* words; /* NULL: what is popular */
	bool dirty, dark, leaves, looked;
	int leaving;	 /* a show that is asked about: -1 for none */
	Episode deletes; /* asked for: its file */
	bool deleting;
	bool captions, waits; /* waits: for the net */
	Job* captions_asked;
	StatusSign show_setting;
	char toast[160];
	uint32_t toast_since;
} at = {.leaving = -1};

/* What plays. The service's thread reads it, and says when it has ended. */
static struct {
	pthread_mutex_t lock;
	Episode episode;
	bool known, ended, played;
	uint32_t saved;
} playing = {.lock = PTHREAD_MUTEX_INITIALIZER};

static void say(const char* text) {
	snprintf(at.toast, sizeof(at.toast), "%s", text);
	at.toast_since = SDL_GetTicks();
	at.dirty = true;
}

static void go(Page page) {
	at.page = page;
	at.dirty = true;
}

// ------------------------------------------------------------------ playing

static bool now_playing(PlaybackSnapshot* snapshot) {
	return PlaybackService_readSnapshot(PlaybackService_global(), snapshot) && snapshot->source == PLAYBACK_SOURCE_PODCAST &&
		   snapshot->state != PLAYBACK_STATE_STOPPED;
}

bool PodcastModule_isActive(void) {
	PlaybackSnapshot snapshot;
	return now_playing(&snapshot);
}

/* Any thread */
static void save_place(bool flush) {
	PlaybackSnapshot snapshot;
	pthread_mutex_lock(&playing.lock);
	if (playing.known && now_playing(&snapshot) && snapshot.state != PLAYBACK_STATE_TRANSITIONING && snapshot.position_ms >= 1000)
		Episode_setProgress(&playing.episode, snapshot.position_ms / 1000, flush);
	__atomic_store_n(&playing.saved, SDL_GetTicks(), __ATOMIC_RELEASE);
	pthread_mutex_unlock(&playing.lock);
}

static bool submit(PlaybackCommandType type, float speed) {
	PlaybackSnapshot snapshot;
	if (!now_playing(&snapshot))
		return false;
	PlaybackCommand command = {.type = type, .session_id = snapshot.session_id};
	if (type == PLAYBACK_CMD_SET_SPEED)
		command.data.speed = speed;
	return PlaybackService_submit(PlaybackService_global(), &command) != 0;
}

void PodcastModule_controlTick(bool natural_completion) {
	PlaybackSnapshot snapshot;
	if (!natural_completion) {
		if (now_playing(&snapshot) && snapshot.state == PLAYBACK_STATE_PLAYING &&
			SDL_GetTicks() - __atomic_load_n(&playing.saved, __ATOMIC_ACQUIRE) >= SAVE_MS)
			save_place(true);
		return;
	}
	(void)PlaybackService_readSnapshot(PlaybackService_global(), &snapshot);
	pthread_mutex_lock(&playing.lock);
	if (playing.known) {
		/* From the net it may have ended for another reason than being over. */
		const int length = snapshot.duration_ms / 1000, reached = snapshot.position_ms / 1000;
		playing.played = snapshot.uri[0] == '/' || length <= 0 || reached <= 0 || reached > length - NEAR_END_S;
		Episode_setProgress(&playing.episode, playing.played ? -1 : reached, true);
		playing.ended = true;
	}
	pthread_mutex_unlock(&playing.lock);
	Player_stop();
	PlaybackService_setActiveSource(PlaybackService_global(), PLAYBACK_SOURCE_NONE);
}

static void load(const PlaybackItem* item) {
	PlaybackService* service = PlaybackService_global();
	if (PlaybackService_replacementQueued(service))
		return; /* it goes on from there */
	Player_setPlaybackProfile(PLAYER_PROFILE_LONGFORM);
	const bool loaded = Player_loadAt(item->uri, item->position_ms) == 0;
	if (PlaybackService_replacementQueued(service))
		return;
	if (loaded) {
		(void)Player_play();
		PlaybackService_setActiveSource(service, PLAYBACK_SOURCE_PODCAST);
		__atomic_store_n(&playing.saved, SDL_GetTicks(), __ATOMIC_RELEASE);
	}
	if (!loaded || PlaybackService_isTransitioning(service))
		PlaybackService_completeTransition(service, PLAYBACK_SOURCE_PODCAST, loaded, loaded ? 0 : -1);
}

void PodcastModule_controlCommand(const PlaybackCommand* command) {
	PlaybackSnapshot snapshot;
	switch (command->type) {
	case PLAYBACK_CMD_LOAD:
		load(&command->data.item);
		break;
	case PLAYBACK_CMD_PLAY:
		(void)Player_play();
		break;
	case PLAYBACK_CMD_PAUSE:
		Player_pause();
		save_place(true);
		break;
	case PLAYBACK_CMD_TOGGLE_PAUSE:
		Player_togglePause();
		save_place(true);
		break;
	case PLAYBACK_CMD_SEEK_ABSOLUTE:
	case PLAYBACK_CMD_SEEK_RELATIVE: /* the service has worked out where to */
		if (PlaybackService_readSnapshot(PlaybackService_global(), &snapshot))
			Player_seek(snapshot.position_ms);
		break;
	case PLAYBACK_CMD_SET_SPEED:
		Player_setPlaybackSpeed(command->data.speed);
		break;
	case PLAYBACK_CMD_STOP:
		save_place(true);
		Player_stop();
		break;
	default:
		break;
	}
}

void PodcastModule_stopForSourceSwitch(void) {
	save_place(true);
	Player_stop();
	pthread_mutex_lock(&playing.lock);
	playing.known = false;
	pthread_mutex_unlock(&playing.lock);
}

// ------------------------------------------------------------------ the player page

/* Nothing of it stays behind, on the screen or in memory. The sound is another matter: that goes on. */
static void clear_player(void) {
	PlayerUI_reset();
	PlayerSeek_reset();
	Spectrum_quitNoPresent();
	UIPlayerLayers_releaseAll();
	Lyrics_clear();
	Job_leave(&at.captions_asked);
}

/* Most of what there is on YouTube to listen to is talk: with its words, when it has some. */
static void open_player(void) {
	char file[768];
	PlayerUI_reset();
	PlayerSeek_reset();
	Lyrics_clear();
	Spectrum_init();
	pthread_mutex_lock(&playing.lock);
	const Episode episode = playing.episode;
	pthread_mutex_unlock(&playing.lock);
	at.captions = Episode_captions(&episode, file, sizeof(file)) && Lyrics_ofFilm(file);
	if (!at.captions && episode.kind == SHOW_CHANNEL)
		at.captions_asked = Captions_ask(episode.id, UILanguage_chosen()[0] ? UILanguage_chosen() : "vi");
	go(PAGE_PLAYING);
}

static bool same_episode(const Episode* a, const Episode* b) {
	return a->kind == b->kind && strcmp(a->id, b->id) == 0 && strcmp(a->show, b->show) == 0;
}

static bool play(SDL_Surface* screen, const Episode* chosen) {
	PlaybackService* service = PlaybackService_global();
	PlaybackSnapshot snapshot;
	Episode now = *chosen;
	char file[1024];
	pthread_mutex_lock(&playing.lock);
	const bool same = playing.known && same_episode(&playing.episode, &now);
	pthread_mutex_unlock(&playing.lock);
	at.back = at.page;
	if (same && now_playing(&snapshot) && snapshot.state != PLAYBACK_STATE_ERROR) { /* it is heard already */
		if (snapshot.state == PLAYBACK_STATE_PAUSED)
			(void)submit(PLAYBACK_CMD_PLAY, 0);
		open_player();
		return true;
	}
	if (!now.address[0] && !Episode_complete(&now)) {
		Begun_drop(&now);
		say(N_("This episode is not there any more"));
		return false;
	}
	const bool on_card = Episode_file(&now, file, sizeof(file));
	at.dirty = true;
	if (!on_card && !Page_goOnline(screen))
		return false; /* it has said why */

	PlaybackItem item = {.source = PLAYBACK_SOURCE_PODCAST, .duration_ms = now.seconds * 1000, .channels = 2, .capabilities = PLAYBACK_CAP_PLAY_PAUSE | PLAYBACK_CAP_SEEK | PLAYBACK_CAP_SPEED, .resumable = true, .auto_play = true};
	if (snprintf(item.uri, sizeof(item.uri), "%s", on_card ? file : now.address) >= (int)sizeof(item.uri)) {
		say(N_("It could not be played"));
		return false;
	}
	now.progress = Episode_progress(&now);
	if (now.progress > 0 && (now.seconds <= 0 || now.progress < now.seconds - 10))
		item.position_ms = now.progress * 1000;
	snprintf(item.stable_id, sizeof(item.stable_id), "%s:%.60s:%.120s", now.kind == SHOW_CHANNEL ? "yt" : "rss", now.show, now.id);
	snprintf(item.title, sizeof(item.title), "%s", now.title);
	snprintf(item.secondary_title, sizeof(item.secondary_title), "%s", now.show_title);
	snprintf(item.description, sizeof(item.description), "%s", now.about);
	Episode_artwork(&now, item.artwork_key, sizeof(item.artwork_key));

	if (PlaybackService_activeSource(service) != PLAYBACK_SOURCE_PODCAST)
		PlaybackService_stopActive(service); /* it keeps its place first */
	else
		save_place(true);
	pthread_mutex_lock(&playing.lock);
	playing.episode = now;
	playing.known = true;
	playing.ended = playing.played = false;
	pthread_mutex_unlock(&playing.lock);
	if (!PlaybackService_load(service, &item)) {
		say(N_("It could not be played"));
		return false;
	}
	PlaybackService_setActiveSource(service, PLAYBACK_SOURCE_PODCAST);
	Dark_touched();
	Episode_heard(&now);
	Begun_add(&now);
	open_player();
	if (item.position_ms > 0) {
		char text[64];
		snprintf(text, sizeof(text), T("Goes on at %d:%02d"), now.progress / 60, now.progress % 60);
		PlayerUI_showNotice(text);
	}
	return true;
}

/* What the lists say about it is as old as they are. */
static void tell_lists(void) {
	pthread_mutex_lock(&playing.lock);
	const Episode now = playing.episode;
	const bool known = playing.known;
	pthread_mutex_unlock(&playing.lock);
	for (int i = 0; known && i <= PAGE_EPISODES; i++)
		for (int j = 0; at.lists[i].list && j < at.lists[i].list->count; j++)
			if (same_episode(&at.lists[i].list->items[j], &now)) {
				at.lists[i].list->items[j].progress = Episode_progress(&now);
				at.lists[i].list->items[j].fresh = false;
			}
}

static void close_player(void) {
	save_place(true);
	tell_lists();
	clear_player();
	Awake_forPlaying(PodcastModule_isActive());
	at.dark = false;
	go(at.back == PAGE_PLAYING ? PAGE_SHOWS : at.back);
}

/* It has ended while nobody or somebody looked. */
static bool take_end(void) {
	pthread_mutex_lock(&playing.lock);
	const bool ended = playing.ended, played = playing.played;
	const Episode episode = playing.episode;
	playing.ended = false;
	pthread_mutex_unlock(&playing.lock);
	if (!ended)
		return false;
	if (played)
		Begun_drop(&episode);
	else
		say(N_("The line broke: it goes on from there when you play it again"));
	tell_lists();
	return true;
}

static void render_player(SDL_Surface* screen) {
	PlaybackSnapshot now = {0};
	(void)PlaybackService_readSnapshot(PlaybackService_global(), &now);
	pthread_mutex_lock(&playing.lock);
	const Episode episode = playing.episode;
	pthread_mutex_unlock(&playing.lock);
	const PlayerPage page = {
		.id = episode.id,
		.kind = at.waits ? "LOADING" : episode.kind == SHOW_CHANNEL ? "YOUTUBE"
																	: "PODCAST",
		.title = episode.title,
		.text = episode.show_title,
		.about = episode.about[0] ? episode.about : NULL,
		.words = at.captions,
		.no_words = Captions_wait(at.captions_asked) ? N_("Looking for its captions...") : N_("This episode has no captions"),
		.speed = now.speed > 0.0f ? now.speed : 1.0f,
		.duration_ms = episode.seconds > 0 ? episode.seconds * 1000 : 0};
	PlayerUI_render(screen, at.show_setting, &page);
	(void)PlayerUI_tick(); /* what moves belongs to this frame too */
}

static void set_speed(float speed) {
	char text[32];
	speed = speed < 0.5f ? 0.5f : speed > 2.0f ? 2.0f
											   : speed;
	(void)submit(PLAYBACK_CMD_SET_SPEED, speed);
	snprintf(text, sizeof(text), T("Speed %.4g\xC3\x97"), speed);
	PlayerUI_showNotice(text);
}

/* True: this pass is over. */
static bool player_dark(SDL_Surface* screen) {
	if (Dark_isAnnounced()) {
		if (Dark_isDue()) {
			at.dark = true;
			clear_player();
			Screen_clear();
			UIApp_presentFrame(screen);
			Dark_begin();
			Dark_wait();
		} else
			Page_wait();
		return true;
	}
	if (!at.dark)
		return false;
	if (Dark_wakePressed()) {
		at.dark = false;
		Dark_end();
		Dark_touched();
		if (PodcastModule_isActive()) {
			const Page back = at.back;
			open_player();
			at.back = back;
		}
		at.dirty = true;
		return false;
	}
	MediaKey event;
	while ((event = Keys_media()) != MEDIA_NONE)
		if (event == MEDIA_PLAY)
			(void)submit(PLAYBACK_CMD_TOGGLE_PAUSE, 0);
	Dark_wait();
	return true;
}

static void show_dark_hint(SDL_Surface* screen) {
	clear_player();
	Screen_clear();
	Over_goesDark(screen);
	UIApp_presentFrame(screen);
}

static void player_input(SDL_Surface* screen) {
	PlaybackSnapshot now;
	const bool there = now_playing(&now);
	Awake_forPlaying(there && now.state == PLAYBACK_STATE_PLAYING);
	PlayerSeek_tick();
	if (Keys_anyDown())
		Dark_touched();
	if (take_end() || !there || now.state == PLAYBACK_STATE_ERROR) {
		const bool failed = there && now.state == PLAYBACK_STATE_ERROR;
		if (failed) {
			PlaybackService_stopActive(PlaybackService_global());
			say(now.uri[0] == '/' ? N_("It could not be played") : N_("This episode cannot be had now"));
		}
		close_player();
		return;
	}
	const bool waits = now.state == PLAYBACK_STATE_TRANSITIONING || NetFile_waits();
	at.dirty |= waits != at.waits;
	at.waits = waits;
	if (Captions_take(&at.captions_asked)) {
		at.captions = Lyrics_getLineCount() > 0;
		at.dirty = true;
	}
	if (Keys_wentDown(KEYS_A)) {
		PlayerUI_pressed(PLAYER_BUTTON_PLAY);
		(void)submit(PLAYBACK_CMD_TOGGLE_PAUSE, 0);
		at.dirty = true;
	} else if (Keys_wentDown(KEYS_B)) {
		close_player();
		return;
	} else if (Keys_repeats(KEYS_LEFT) || Keys_repeats(KEYS_RIGHT)) {
		PlayerSeek_step(PLAYBACK_SOURCE_PODCAST, Keys_repeats(KEYS_LEFT) ? -15000 : 30000);
		at.dirty = true;
	} else if (Keys_wentDown(KEYS_UP) || Keys_wentDown(KEYS_DOWN)) {
		set_speed(now.speed + (Keys_wentDown(KEYS_UP) ? 0.25f : -0.25f));
		at.dirty = true;
	} else if (Keys_wentDown(KEYS_L2) || Keys_wentDown(KEYS_FN1)) {
		PlayerUI_nextVisualizer();
		at.dirty = true;
	} else if (Keys_wentDown(KEYS_R2) || Keys_wentDown(KEYS_FN2)) {
		at.captions = !at.captions;
		at.dirty = true;
	} else if (Keys_tapped(KEYS_SELECT, SDL_GetTicks())) {
		Dark_announce();
		show_dark_hint(screen);
		return;
	}
	if (now.state == PLAYBACK_STATE_PLAYING && Dark_comes()) {
		show_dark_hint(screen);
		return;
	}
	if (PlayerUI_captureVisualSnapshot())
		at.dirty = true;
}

// ------------------------------------------------------------------ the lists

static void ask_for(Page page) {
	Episodes* l = &at.lists[page];
	Job_leave(&l->asked);
	l->asked = Episodes_ask(page == PAGE_NEW ? EPISODES_NEW : page == PAGE_KEPT ? EPISODES_KEPT
																				: EPISODES_OF_SHOW,
							at.show);
	l->old = false;
}

static void all_are_old(void) {
	for (int i = 0; i <= PAGE_EPISODES; i++)
		at.lists[i].old = true;
}

static void drop_list(Page page) {
	Episodes* l = &at.lists[page];
	Job_leave(&l->asked);
	Episodes_drop(l->list);
	*l = (Episodes){.old = true};
}

static bool has_list(Page page) {
	return page == PAGE_NEW || page == PAGE_KEPT || page == PAGE_EPISODES;
}

static void tend_lists(void) {
	static Episode coming[COMING_MOST];
	const int count = Episodes_coming(coming, COMING_MOST);
	if (count < at.coming_count)
		all_are_old(); /* one has come, or is not wanted any more */
	if (count != at.coming_count)
		at.dirty = true;
	memcpy(at.coming, coming, sizeof(coming[0]) * (size_t)count);
	at.coming_count = count;
	if (!has_list(at.page))
		return;
	Episodes* l = &at.lists[at.page];
	if (l->asked && Job_done(l->asked)) {
		Episodes_drop(l->list);
		l->list = Job_take(&l->asked);
		at.dirty = true;
	}
	if (l->old && !l->asked)
		ask_for(at.page);
}

static int row_count(void) {
	const EpisodeList* list = at.lists[at.page].list;
	return (at.page == PAGE_KEPT ? at.coming_count : 0) + (list ? list->count : 0);
}

static const Episode* episode_at(int row) {
	const EpisodeList* list = at.lists[at.page].list;
	if (at.page == PAGE_KEPT) {
		if (row < at.coming_count)
			return &at.coming[row];
		row -= at.coming_count;
	}
	return list && row >= 0 && row < list->count ? &list->items[row] : NULL;
}

static const Episode* chosen(void) {
	return has_list(at.page) ? episode_at(at.lists[at.page].selected) : NULL;
}

static void show_episode(void* unused, int i, UIMediaRow* row) {
	const Episode* episode = episode_at(i);
	(void)unused;
	if (episode)
		Episode_row(episode, at.page != PAGE_EPISODES, row);
	if (episode && at.page == PAGE_KEPT && row->chip && strcmp(row->chip, "SAVED") == 0)
		row->chip = NULL; /* all of them are, here */
}

static char** episode_hints(const Episode* episode) {
	static char* hints[9];
	int count = 0, percent;
	const EpisodePlace place = Episode_place(episode, &percent);
	hints[count++] = "B", hints[count++] = "BACK";
	hints[count++] = "X", hints[count++] = place == EPISODE_AWAY ? N_("DOWNLOAD") : place == EPISODE_FAILED ? N_("TRY AGAIN")
																				: place == EPISODE_ON_CARD	? N_("DELETE")
																											: N_("CANCEL");
	hints[count++] = "Y", hints[count++] = N_("SEARCH");
	hints[count++] = "A", hints[count++] = episode->progress > 0 ? N_("RESUME") : N_("PLAY");
	hints[count] = NULL;
	return hints;
}

static void download_or_not(const Episode* episode) {
	int percent;
	switch (Episode_place(episode, &percent)) {
	case EPISODE_ON_CARD: /* X has downloaded it, too: asked, as for a song of the library */
		at.deletes = *episode;
		at.deleting = true;
		break;
	case EPISODE_WAITS:
	case EPISODE_COMES:
		Episode_cancel(episode);
		say(N_("Download cancelled"));
		break;
	default:
		say(Episode_download(episode) ? N_("Downloading...") : N_("It could not be downloaded"));
		break;
	}
	at.dirty = true;
}

// ------------------------------------------------------------------ what is shown

static void render_loading(SDL_Surface* screen) {
	UIKit_renderSkeleton(screen, UIKit_contentTop(), screen->h - UIKit_hintStripHeight(), DP(DP_PILL) * 3 / 2, true, true);
	UIKit_renderHintStrip(screen, (char*[]){"B", "BACK", "Y", "SEARCH", NULL});
}

static void render_shows(SDL_Surface* screen) {
	const int begun = ShowShelves_begun();
	if (begun + Shows_count() == 0) {
		UIKit_renderEmptyPage(screen, UI_GLYPH_PODCAST, "No podcasts yet", "Search for one, or see what is popular",
							  (char*[]){"B", "BACK", "Y", "SEARCH", "A", "FIND SOME", NULL});
		return;
	}
	ShowShelves_paint(screen, at.shelf);
	UIApp_renderHintStrip(screen, (char*[]){"B", "BACK", "X", "REFRESH", "Y", "SEARCH", "A", at.shelf < begun ? "RESUME" : "OPEN", NULL});
}

static void render_episodes(SDL_Surface* screen) {
	Episodes* l = &at.lists[at.page];
	Show show = {0};
	char facts[200];
	const int count = row_count();
	if (!count) {
		if (l->asked || l->old || !l->list || Shows_isRefreshing())
			render_loading(screen);
		else if (at.page == PAGE_NEW)
			UIKit_renderEmptyPage(screen, UI_GLYPH_PODCAST, "Nothing new", "What came out in the last weeks and was not heard yet is here",
								  (char*[]){"B", "BACK", "Y", "SEARCH", "A", "REFRESH", NULL});
		else if (at.page == PAGE_KEPT)
			UIKit_renderEmptyPage(screen, UI_GLYPH_DOWNLOAD, "No downloaded episodes", "Episodes play without that; downloaded ones do so without a network",
								  (char*[]){"B", "BACK", "Y", "SEARCH", NULL});
		else
			UIKit_renderEmptyPage(screen, UI_GLYPH_PODCAST, "No episodes available", NULL, (char*[]){"B", "BACK", "A", "REFRESH", NULL});
		return;
	}
	l->selected = l->selected < 0 ? 0 : l->selected >= count ? count - 1
															 : l->selected;
	const bool of_show = at.page == PAGE_EPISODES && Shows_get(at.show, &show);
	if (of_show && show.kind == SHOW_CHANNEL)
		snprintf(show.about, sizeof(show.about), T("Latest: %s"), episode_at(0)->title);
	snprintf(facts, sizeof(facts), "%s%s", show.by, show.by[0] ? UIKit_META_SEP : "");
	const size_t used = strlen(facts);
	snprintf(facts + used, sizeof(facts) - used, TN(count, "%d episode", "%d episodes"), count);
	const UIMediaHead head = {of_show ? Show_picture(&show, DP(84)) : NULL, show.title, facts, show.about};
	const UIMediaList list = {.id = of_show ? (const void*)(intptr_t)(at.show + 1) : (const void*)l, .count = count, .selected = l->selected, .first = &l->first, .row = show_episode, .head = of_show ? &head : NULL, .hints = episode_hints(episode_at(l->selected))};
	UIApp_renderMediaList(screen, &list);
}

static void show_found(void* ctx, int i, UIMediaRow* row) {
	FoundShow_row((const FoundShow*)ctx + i, row);
}

static void render_found(SDL_Surface* screen) {
	const FoundShow* found;
	bool looking, silent;
	const int count = Shows_found(&found, &looking, &silent);
	if (!count) {
		if (looking)
			render_loading(screen);
		else
			UIKit_renderEmptyPage(screen, UI_GLYPH_SEARCH, silent ? "There was no answer" : "Nothing was found",
								  silent ? "The net may be slow just now" : "Other words may help", (char*[]){"B", "BACK", "Y", "NEW SEARCH", NULL});
		return;
	}
	at.found = at.found >= count ? count - 1 : at.found;
	const UIMediaList list = {.id = &at.found, .count = count, .selected = at.found, .first = &at.found_first, .row = show_found, .ctx = (void*)found, .hints = (char*[]){"B", "BACK", "Y", "NEW SEARCH", "A", Shows_indexOf(&found[at.found]) >= 0 ? N_("OPEN") : N_("SUBSCRIBE"), NULL}};
	UIApp_renderMediaList(screen, &list);
}

static void render(SDL_Surface* screen) {
	Show show;
	if (at.page == PAGE_PLAYING) {
		render_player(screen);
		return;
	}
	if (at.page < PAGE_TABS)
		UIApp_setHeaderTabs(tabs, PAGE_TABS, at.page);
	else
		UIApp_clearHeaderTabs();
	const bool of_show = at.page == PAGE_EPISODES && Shows_get(at.show, &show);
	UIApp_beginPage(screen, at.page < PAGE_TABS ? tabs[at.page] : of_show ? show.title
															  : at.words  ? N_("Search Results")
																		  : N_("Top Shows"),
					at.show_setting);
	UIKit_renderToast(screen, at.toast, at.toast_since);
	if (at.page == PAGE_SHOWS)
		render_shows(screen);
	else if (at.page == PAGE_FOUND)
		render_found(screen);
	else
		render_episodes(screen);
	if (at.leaving >= 0 && Shows_get(at.leaving, &show))
		UIDialog_ask(screen, "Unsubscribe?", show.title, N_("UNSUBSCRIBE"));
	if (at.deleting)
		UIDialog_ask(screen, "Delete this download?", at.deletes.title, N_("DELETE"));
}

// ------------------------------------------------------------------ the buttons

static void open_show(int index) {
	if (index != at.show || !at.lists[PAGE_EPISODES].list)
		drop_list(PAGE_EPISODES);
	at.show = index;
	go(PAGE_EPISODES);
}

static void look(SDL_Surface* screen, bool popular) {
	if (!Page_goOnline(screen)) {
		at.dirty = true; /* it has said why */
		return;
	}
	char* words = popular ? NULL : TypingPage_run(screen, &(TypingWish){N_("Search Podcasts and Channels"), at.words, "searches-podcasts", &TypingPage_youtube});
	at.dirty = true;
	if (!words && !popular)
		return;
	free(at.words);
	at.words = words;
	at.found = at.found_first = 0;
	Shows_look(words);
	Thumbs_retry();
	go(PAGE_FOUND);
}

static void refresh(SDL_Surface* screen, int index) {
	if (Shows_isRefreshing())
		say(N_("Already refreshing..."));
	else if (Page_goOnline(screen)) {
		Thumbs_retry();
		if (Shows_refresh(index))
			say(N_("Checking for new episodes..."));
	}
	at.dirty = true;
}

static void follow(SDL_Surface* screen) {
	const FoundShow* found;
	bool looking, silent;
	const int count = Shows_found(&found, &looking, &silent);
	if (at.found >= count)
		return;
	int index = Shows_indexOf(&found[at.found]);
	if (index < 0) {
		if (found[at.found].kind == SHOW_PODCAST) { /* its feed is read first */
			UIDialog_showBusy(screen, found[at.found].title, "Subscribing...", false);
			UIApp_presentFrame(screen);
		}
		index = Shows_follow(&found[at.found]);
		say(index >= 0 ? N_("Subscribed!") : Shows_problem());
		at.lists[PAGE_NEW].old = true;
	} else
		open_show(index);
	at.dirty = true;
}

static int menu(MenuItem* items, int most) {
	const Episode* episode = chosen();
	int count = 0, percent;
	if (at.page == PAGE_PLAYING) {
		pthread_mutex_lock(&playing.lock);
		const Episode now = playing.episode;
		pthread_mutex_unlock(&playing.lock);
		if (Episode_place(&now, &percent) == EPISODE_AWAY)
			Page_addChoiceOf(items, &count, most, "Download", CTX_DOWNLOAD);
		Page_addChoiceOf(items, &count, most, "Playback Controls", CHOICE_BUTTONS);
		return count;
	}
	if (episode) {
		const EpisodePlace place = Episode_place(episode, &percent);
		Page_addChoiceOf(items, &count, most, place == EPISODE_ON_CARD ? "Delete Download" : place == EPISODE_WAITS || place == EPISODE_COMES ? "Cancel the Download"
																																			  : "Download",
						 CTX_REMOVE);
		if (place == EPISODE_FAILED)
			Page_addChoiceOf(items, &count, most, "Do Not Download", CTX_GIVE_UP);
		Page_addChoiceOf(items, &count, most, episode->progress < 0 ? "Mark as Unplayed" : "Mark as Played", CTX_PLAYED);
	}
	if (at.page == PAGE_SHOWS || at.page == PAGE_NEW || at.page == PAGE_EPISODES)
		Page_addChoiceOf(items, &count, most, "Look for New Episodes", CTX_REFRESH);
	if (at.page == PAGE_EPISODES || (at.page == PAGE_SHOWS && at.shelf >= ShowShelves_begun() && Shows_count()))
		Page_addChoiceOf(items, &count, most, "Unsubscribe", CTX_LEAVE);
	if (at.page != PAGE_EPISODES)
		Page_addChoiceOf(items, &count, most, "Top Shows", CTX_POPULAR);
	Page_addChoiceOf(items, &count, most, "Quit App", CHOICE_QUIT);
	return count;
}

static void menu_chosen(SDL_Surface* screen, int id) {
	const Episode* episode = chosen();
	at.dirty = true;
	switch (id) {
	case CTX_REFRESH:
		refresh(screen, at.page == PAGE_EPISODES ? at.show : -1);
		break;
	case CTX_LEAVE:
		at.leaving = at.page == PAGE_EPISODES ? at.show : at.shelf - ShowShelves_begun();
		break;
	case CTX_POPULAR:
		look(screen, true);
		break;
	case CTX_REMOVE:
		if (episode)
			download_or_not(episode);
		break;
	case CTX_GIVE_UP:
		if (episode)
			Episode_cancel(episode);
		break;
	case CTX_DOWNLOAD:
		pthread_mutex_lock(&playing.lock);
		const Episode now = playing.episode;
		pthread_mutex_unlock(&playing.lock);
		PlayerUI_showNotice(Episode_download(&now) ? N_("Downloading...") : N_("It could not be downloaded"));
		break;
	case CTX_PLAYED:
		if (episode) {
			Episode* item = (Episode*)episode; /* of a list of this page */
			const bool played = item->progress < 0;
			Episode_setProgress(item, played ? 0 : -1, true);
			Episode_heard(item);
			if (!played)
				Begun_drop(item);
			item->progress = played ? 0 : -1;
			item->fresh = false;
			say(played ? N_("Marked as unplayed") : N_("Marked as played"));
			at.lists[PAGE_NEW].old = true;
		}
		break;
	}
}

/* False: the section is left. */
static bool list_input(SDL_Surface* screen) {
	const int step = at.page < PAGE_TABS ? Page_tabStep() : 0;
	if (step) {
		at.toast[0] = '\0';
		go((Page)((at.page + PAGE_TABS + step) % PAGE_TABS));
		return true;
	}
	if (Keys_wentDown(KEYS_Y)) {
		look(screen, false);
		return true;
	}
	if (Keys_wentDown(KEYS_B)) {
		at.toast[0] = '\0';
		if (at.page < PAGE_TABS)
			return false;
		if (at.page == PAGE_FOUND)
			Shows_stopLooking();
		go(PAGE_SHOWS);
		return true;
	}
	if (at.page == PAGE_SHOWS) {
		const int begun = ShowShelves_begun(), total = begun + Shows_count();
		bool moved = false;
		at.shelf = at.shelf >= total ? (total > 0 ? total - 1 : 0) : at.shelf;
		at.shelf = ShowShelves_navigate(at.shelf, &moved);
		at.dirty |= moved;
		if (Keys_wentDown(KEYS_X) && Shows_count())
			refresh(screen, -1);
		else if (Keys_wentDown(KEYS_A) && !total)
			look(screen, true);
		else if (Keys_wentDown(KEYS_A) && at.shelf < begun) {
			Episode episode;
			if (Begun_get(at.shelf, &episode))
				(void)play(screen, &episode);
		} else if (Keys_wentDown(KEYS_A))
			open_show(at.shelf - begun);
	} else if (at.page == PAGE_FOUND) {
		const FoundShow* found;
		bool looking, silent;
		if (UIApp_navigateRows(&at.found, Shows_found(&found, &looking, &silent)))
			at.dirty = true;
		else if (Keys_wentDown(KEYS_A))
			follow(screen);
	} else {
		Episodes* l = &at.lists[at.page];
		if (UIApp_navigateRows(&l->selected, row_count()))
			at.dirty = true;
		const Episode* episode = chosen();
		if (Keys_wentDown(KEYS_A) && episode)
			(void)play(screen, episode);
		else if (Keys_wentDown(KEYS_A) && !row_count() && at.page != PAGE_KEPT)
			refresh(screen, at.page == PAGE_EPISODES ? at.show : -1);
		else if (Keys_wentDown(KEYS_X) && episode)
			download_or_not(episode);
	}
	return true;
}

/* True: this pass is over. */
static bool ask_first(SDL_Surface* screen) {
	if (at.leaving < 0 && !at.deleting)
		return false;
	if (Keys_wentDown(KEYS_A) && at.deleting) {
		Episode_remove(&at.deletes);
		all_are_old();
		say(N_("Download deleted"));
	} else if (Keys_wentDown(KEYS_A)) {
		PlaybackSnapshot snapshot;
		Show show;
		if (Shows_get(at.leaving, &show) && now_playing(&snapshot)) {
			pthread_mutex_lock(&playing.lock);
			const bool its = playing.episode.kind == show.kind && strcmp(playing.episode.show, show.id) == 0;
			pthread_mutex_unlock(&playing.lock);
			if (its)
				PlaybackService_stopActive(PlaybackService_global());
		}
		Shows_leave(at.leaving);
		for (int i = 0; i <= PAGE_EPISODES; i++)
			drop_list((Page)i);
		say(N_("Unsubscribed"));
		at.show = -1;
		at.page = at.page == PAGE_EPISODES ? PAGE_SHOWS : at.page;
	}
	if (Keys_wentDown(KEYS_A) || Keys_wentDown(KEYS_B)) {
		at.leaving = -1;
		at.deleting = false;
		at.dirty = true;
	}
	if (at.dirty && !Dark_is()) {
		at.dirty = false;
		render(screen);
		UIApp_presentFrame(screen);
	}
	Page_wait();
	return true;
}

static void tend(void) {
	Shows_tick();
	if (Shows_poll())
		at.dirty = at.dirty || at.page != PAGE_PLAYING;
	tend_lists();
	switch (Shows_refreshed()) {
	case REFRESH_DONE:
		all_are_old();
		at.dirty = true;
		break;
	case REFRESH_NO_ANSWER:
		say(N_("There was no answer"));
		break;
	default:
		break;
	}
	if (at.page != PAGE_PLAYING)
		(void)take_end();
}

static PageEnd run(SDL_Surface* screen) {
	while (1) {
		Keys_poll();
		if (!Dark_is()) {
			tend();
			if (Thumbs_poll())
				at.dirty = true;
		}
		if (ask_first(screen))
			continue;
		if (at.page == PAGE_PLAYING && player_dark(screen))
			continue;

		MenuItem items[8];
		const int count = Dark_isOverPage() ? 0 : menu(items, 8);
		const PageInput global = Page_input(screen, &at.show_setting, at.page == PAGE_PLAYING ? HELP_PODCAST : 0,
											items, count, at.page == PAGE_PLAYING);
		at.dirty |= global.dirty;
		if (global.leave) {
			save_place(true);
			return PAGE_QUIT;
		}
		if (global.chosen > 0) {
			menu_chosen(screen, global.chosen);
			continue;
		}
		if (global.taken) {
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}

		if (at.page == PAGE_PLAYING) {
			player_input(screen);
			if (at.page != PAGE_PLAYING && at.leaves)
				return PAGE_BACK;
			if (Dark_isAnnounced())
				continue;
		} else if (!list_input(screen))
			return PAGE_BACK;

		Page_tend(&at.dirty, &at.show_setting);
		Page_tickToast(at.toast, at.toast_since, &at.dirty);
		if (UIApp_pageTransitionNeedsRender())
			at.dirty = true;
		if (!Dark_is()) {
			if (at.dirty) {
				at.dirty = false;
				render(screen);
				UIApp_presentFrame(screen);
			} else if (at.page == PAGE_PLAYING && PlayerUI_tick())
				UISprites_present();
		}
		Page_wait();
	}
}

PageEnd PodcastModule_run(SDL_Surface* screen, bool opens_player) {
	Shows_init();
	Thumbs_retry();
	clear_player();
	at.dark = false;
	at.leaving = -1;
	at.deleting = false;
	at.toast[0] = '\0';
	at.show_setting = STATUS_NONE;
	at.leaves = opens_player;
	Dark_end();
	Dark_callOff();
	Dark_touched();
	all_are_old();
	(void)take_end();
	at.page = at.page >= PAGE_TABS ? PAGE_SHOWS : at.page;
	at.dirty = true;
	if (opens_player && PodcastModule_isActive()) {
		at.back = PAGE_SHOWS;
		open_player();
	} else {
		at.leaves = false;
		if (!at.looked && Shows_count() && Shows_areOld() && State_isOnline())
			at.looked = Shows_refresh(-1); /* once, while the app is open */
	}
	const PageEnd reason = run(screen);
	if (at.page == PAGE_PLAYING)
		clear_player();
	UIApp_clearHeaderTabs();
	return reason;
}
