#include "home.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "platform/platform.h"
#include "folder.h"
#include "covers.h"
#include "home_page.h"
#include "local_play.h"
#include "music_icons.h"
#include "name_cover.h"
#include "online.h"
#include "online_song.h"
#include "playback/playback_service.h"
#include "radio.h"
#include "station_lists.h"
#include "resume.h"
#include "show_views.h"
#include "shows.h"
#include "thumbs.h"
#include "ui_player.h"
#include "ui_utils.h"
#include "update.h"
#include "nxui/app/ui_dock.h"
#include "nxui/app/ui_cover.h"
#include "nxui/app/ui_cover_panel.h"
#include "nxui/app/ui_effects.h"
#include "nxui/app/ui_glyphs.h"
#include "nxui/app/ui_host.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_layout.h"
#include "nxui/app/ui_motion.h"
#include "nxui/app/ui_player_layers.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_sprites.h"
#include "nxui/app/ui_tokens.h"

/* ---------------------------------------------------------------------------
 * Home: a stage with one thing on it, and under it a row of what can be on it.
 *
 *   +---------+                     +------+   UP NEXT
 *   |         |                     | cover|   # A song
 *   | picture |  Library            +------+   # Another
 *   |         |  what is in it      The song   # And one more
 *   +---------+                     --o-----   # The last one that has room
 *
 *        ~     |||     ((.))     o     =-=
 *
 * LEFT and RIGHT put another one on the stage, A opens it. The row has only signs: the stage says
 * large what the selected one is, and always looks the same, a picture and words. A section has a
 * picture of what is in it, four covers as one or a single one, or its sign on glass. What plays is
 * there in short, for it has a page of its own; Home says what that page does not: the songs that come
 * after it. Where nothing is known to come (a station, an episode, the last song) it has its cover as
 * large as the others. The room behind the
 * page takes the picture's colours, so nothing needs a colour or a frame of its own. In the row
 * only what is selected lies on glass (ui_dock.h).
 *
 * All of it is painted once and moved by the GPU. The timeline lies on top as sprites of its
 * own, so a second that passes costs two small labels.
 * ------------------------------------------------------------------------- */

#define COVERS 4 /* that make one picture */
#define PLACES 8 /* folders and songs of the card that may have one */
#define MUSIC CARD_PATH "/Music"
#define TURN_MS 320u /* the one leaves the stage and the other one comes */
#define GONE 0.25f	 /* so soon it is gone */

enum { TRACK = -1,
	   LIBRARY,
	   RADIO,
	   PODCASTS,
	   SETTINGS,
	   SECTIONS };

typedef struct {
	const char *name, *glyph, *about;
	SDL_Surface *dark, *light;
	bool tried;
} Entry;

/* What plays has the first place, where there is anything. */
static Entry playing_entry = {.glyph = "audio-waveform"}, last_entry = {.glyph = "history"};
static Entry sections[SECTIONS] = {
	{.name = N_("Library"), .glyph = "library", .about = N_("Your songs, and any from the net")},
	{.name = N_("Radio"), .glyph = "radio", .about = N_("Live stations worldwide")},
	{.name = N_("Podcasts"), .glyph = "mic", .about = N_("Shows and YouTube channels")},
	{.name = N_("Settings"), .glyph = "sliders-horizontal", .about = N_("Playback, language and storage")},
};

static UIDock dock;

UIDock* Home_dock(void) {
	return &dock;
}

static struct {
	int mode; /* HomeFirst */
	SDL_Surface* screen;
	PlaybackSnapshot track; /* what plays */
	char artwork_id[24];
	SDL_Rect stage;
	SDL_Rect cover, rail; /* on it, the rail of the timeline */
	bool in_short;		  /* with what comes next, and a rail without labels */
	int second;			  /* that the labels show */
	SDL_Surface *line, *times;
} home;

/* What a place in the row stands for. */
static int what_of(int place) {
	return home.mode == HOME_FIRST_NOTHING ? place : place - 1;
}

static Entry* entry_of(int what) {
	return what >= 0 ? &sections[what] : home.mode == HOME_FIRST_LAST ? &last_entry
																	  : &playing_entry;
}

/* The stage and the row, between the header and the hints; how many places there are. */
static int lay_out(const SDL_Surface* screen, SDL_Rect places[UI_DOCK_MOST]) {
	const int w = DP(48), h = DP(28), gap = DP(5), top = UIKit_contentTop() + DP(1), edge = DP(DP_EDGE + DP_TITLE_IN);
	const int foot = screen->h - UIKit_hintStripHeight() - DP(4);
	const int count = home.mode == HOME_FIRST_NOTHING ? SECTIONS : SECTIONS + 1;
	const int left = (screen->w - count * w - (count - 1) * gap) / 2;
	const SDL_Rect room = {edge, top, screen->w - edge * 2, foot - h - DP(9) - top};
	const UIPair pair = UILayout_pair(room, DP(130), DP(100), DP(12));
	home.stage = (SDL_Rect){room.x, pair.picture.y, room.w, pair.picture.h};
	for (int i = 0; i < count; i++)
		places[i] = (SDL_Rect){left + i * (w + gap), foot - h, w, h};
	return count;
}

static void home_format_time(char* out, size_t size, int ms) {
	int s = ms > 0 ? ms / 1000 : 0;
	if (s >= 3600)
		snprintf(out, size, "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
	else
		snprintf(out, size, "%d:%02d", s / 60, s % 60);
}

/* Text through the shared cache, cut to `max_w`. */
static void home_text(SDL_Surface* picture, TTF_Font* f, const char* text, SDL_Color c, int x, int y, int max_w) {
	if (text[0] && max_w > 0)
		UIApp_drawTextFit(picture, f, text, c, x, y, max_w);
}

static int home_text_w(TTF_Font* f, const char* text) {
	int w = 0;
	if (text[0])
		Text_measure(f, text, &w, NULL);
	return w;
}

/* ------------------------------------------------------------------ what is in a section */

/* The folders and songs of the card, the last changed one first. Looked through once each time Home opens. */
static struct {
	char path[512];
	time_t when;
} places_with_music[PLACES];
static int places_count;
static bool places_known, more_known;

static void look_through_card(void) {
	places_known = true;
	places_count = 0;
	DIR* folder = opendir(MUSIC);
	for (struct dirent* e; folder && (e = readdir(folder));) {
		char path[sizeof(places_with_music[0].path)];
		struct stat st;
		if (e->d_name[0] == '.' || snprintf(path, sizeof(path), "%s/%s", MUSIC, e->d_name) >= (int)sizeof(path) || stat(path, &st) != 0 ||
			!(S_ISDIR(st.st_mode) || Folder_isSong(e->d_name)))
			continue;
		int at = places_count;
		while (at > 0 && places_with_music[at - 1].when < st.st_mtime)
			at--;
		if (at >= PLACES)
			continue;
		const int moved = places_count < PLACES ? places_count - at : PLACES - 1 - at;
		memmove(&places_with_music[at + 1], &places_with_music[at], sizeof(places_with_music[0]) * (size_t)moved);
		snprintf(places_with_music[at].path, sizeof(places_with_music[at].path), "%s", path);
		places_with_music[at].when = st.st_mtime;
		places_count += places_count < PLACES;
	}
	if (folder)
		closedir(folder);
}

/* Covers for a picture, shares of the caches' own. */
typedef struct {
	SDL_Surface* covers[COVERS];
	int count, most, side;
	bool waits; /* the card has not said yet what else there is */
} Covers4;

static void add_cover(Covers4* c, SDL_Surface* cover) {
	if (cover && c->count < c->most && (cover = UICover_share(cover)))
		c->covers[c->count++] = cover;
}

static void add_made(Covers4* c, SDL_Surface* cover) {
	add_cover(c, cover);
	SDL_FreeSurface(cover);
}

/* Songs from the net that were heard last, and what is new on the card. */
static void library_covers(Covers4* c) {
	const OnlineItem* recent;
	const int online = Online_recent(&recent), radius = 0;
	uint64_t shown[COVERS] = {0};
	for (int i = 0; i < online && i < 2; i++) {
		char id[ONLINE_SONG_ID], file[96], url[96];
		if (!OnlineSong_id(recent[i].path, id))
			continue;
		Online_picture(recent[i].path, file, sizeof(file), url, sizeof(url));
		add_cover(c, Thumbs_look(file, url, c->side, radius));
		c->waits = c->waits || !Covers_known(file, c->side, radius);
	}
	for (int i = 0, known = 0; i < places_count && c->count < c->most; i++) {
		const CoverInfo* info = Covers_look(places_with_music[i].path, c->side, radius);
		bool there = !info || !info->image;
		c->waits = c->waits || !info;
		for (int k = 0; k < known && !there; k++)
			there = shown[k] == info->image_id;
		if (there)
			continue;
		if (known < COVERS)
			shown[known++] = info->image_id;
		add_cover(c, info->image);
	}
}

/* The one that was on last, and those at the top of the list. */
static void radio_covers(Covers4* c) {
	const Station* stations;
	const int count = OwnStations_all(&stations), last = OwnStations_find(Radio_url());
	for (int i = -1; i < count && c->count < c->most; i++) {
		const int at = i < 0 ? last : i;
		if (at >= 0 && at < count && (i < 0 || i != last))
			add_made(c, NameCover_named(stations[at].name, c->side));
	}
}

/* Those with something new first. */
static void podcast_covers(Covers4* c) {
	const int count = more_known ? Shows_count() : 0;
	for (int round = 0; round < 2; round++)
		for (int i = 0; i < count && c->count < c->most; i++) {
			Show show;
			if (!Shows_get(i, &show) || (show.fresh > 0) != (round == 0))
				continue;
			SDL_Surface* picture = Show_shelfPicture(&show, c->side, 0);
			c->waits = c->waits || !picture;
			add_cover(c, picture);
		}
	c->waits = c->waits || !more_known;
}

static void find_covers(int what, Covers4* c, int most, int side) {
	static void (*const find[SECTIONS])(Covers4*) = {library_covers, radio_covers, podcast_covers, NULL};
	*c = (Covers4){.most = most, .side = side};
	if (find[what])
		find[what](c);
}

static void drop_covers(Covers4* c) {
	for (int i = 0; i < c->count; i++)
		SDL_FreeSurface(c->covers[i]);
	c->count = 0;
}

/* One line of news about a section, "" without any. */
static void say_news(int what, char* out, size_t size) {
	const Station* stations;
	int fresh = 0;
	out[0] = '\0';
	const OnlineItem* recent;
	if (what == LIBRARY && Online_recent(&recent) > 0) {
		snprintf(out, size, T("Heard last: %s"), recent[0].title);
	} else if (what == LIBRARY && places_count > 0) {
		char name[256];
		name_of_file(places_with_music[0].path, name, sizeof(name));
		snprintf(out, size, T("Latest: %s"), name);
	} else if (what == RADIO) {
		const int count = OwnStations_all(&stations);
		snprintf(out, size, TN(count, "%d station", "%d stations"), count);
	} else if (what == PODCASTS && more_known && Shows_count() > 0) {
		for (int i = 0; i < Shows_count(); i++) {
			Show show;
			fresh += Shows_get(i, &show) ? show.fresh : 0;
		}
		if (fresh > 0)
			snprintf(out, size, TN(fresh, "%d new episode", "%d new episodes"), fresh);
		else
			snprintf(out, size, TN(Shows_count(), "%d show", "%d shows"), Shows_count());
	} else if (what == SETTINGS && Update_known()[0]) {
		snprintf(out, size, T("Version %s is out"), Update_known());
	}
}

bool Home_loadMore(void) {
	if (more_known)
		return false;
	Shows_init();
	return more_known = true;
}

/* ------------------------------------------------------------------ on the stage */

/* As large as the player has it, which flies there from here and must not have to wait for it. */
static TrackArtwork home_artwork(void) {
	const int side = PlayerUI_coverSide(home.screen);
	TrackArtwork artwork = begin_track_artwork(home.screen, &home.track, side);
	if (!artwork.searching)
		make_track_artwork(&artwork, &home.track, NULL, side);
	return artwork;
}

/* Paused or, being a station, stopped. */
static bool home_waits(void) {
	return home.track.state == PLAYBACK_STATE_PAUSED || home.track.state == PLAYBACK_STATE_STOPPED;
}

static bool home_has_timeline(void) {
	return home.mode == HOME_FIRST_NOW && home.track.duration_ms > 0 && !home.track.live;
}

static SDL_Surface* glyph_of(Entry* e, bool light) {
	if (!e->tried) {
		e->tried = true;
		UIGlyphs_loadPair(e->glyph, &e->dark, &e->light);
	}
	return light ? e->dark : e->light;
}

/* The picture of a section, four covers as one or a single one, kept as long as it is made of the same: also while another
 * page is open, or the way back to this one would begin with a tenth of a second of making them. */
typedef struct {
	SDL_Surface* picture;
	uint64_t made_of; /* 0: nobody has looked yet */
} Square;
static Square squares[SECTIONS];

/* Tells one cover from another by a few of its pixels. */
static uint64_t some_of(uint64_t hash, const SDL_Surface* s) {
	for (int y = s->h / 32; y < s->h; y += s->h / 16 + 1) {
		const uint32_t* row = (const uint32_t*)((const uint8_t*)s->pixels + (size_t)y * s->pitch);
		for (int x = s->w / 32; x < s->w; x += s->w / 16 + 1)
			hash = (hash ^ row[x]) * UINT64_C(1099511628211);
	}
	return hash;
}

static uint64_t made_of_stations(void) {
	const Station* stations;
	const int count = OwnStations_all(&stations);
	uint64_t hash = UISprites_key(7 + (uint64_t)count, Radio_url());
	for (int i = 0; i < count && i <= COVERS; i++)
		hash = UISprites_key(hash, stations[i].name);
	return hash;
}

/* NULL: there are no covers, and it has its sign. While the card has not said all there is, what was there stays. */
static SDL_Surface* square_of(int what, int side) {
	Square* q = &squares[what];
	const int gap = DP(1), half = (side - gap) / 2;
	uint64_t made_of = what == RADIO ? made_of_stations() : 1;
	if (what == SETTINGS || (what == RADIO && made_of == q->made_of))
		return q->picture;
	Covers4 c;
	find_covers(what, &c, COVERS, half);
	if (c.count < COVERS && !c.waits) {
		drop_covers(&c);
		find_covers(what, &c, 1, side);
	}
	for (int i = 0; what != RADIO && i < c.count; i++)
		made_of = some_of(made_of * 31u + (uint64_t)i, c.covers[i]);
	if (!c.waits && made_of != q->made_of) {
		SDL_Surface* s = c.count ? SDL_CreateRGBSurfaceWithFormat(0, side, side, 32, SDL_PIXELFORMAT_ARGB8888) : NULL;
		for (int i = 0; s && c.count == COVERS && i < COVERS; i++)
			UICover_paint(s, c.covers[i], (SDL_Rect){i % 2 ? side - half : 0, i / 2 ? side - half : 0, half, half}, 0);
		if (s && c.count < COVERS)
			UICover_paint(s, c.covers[0], (SDL_Rect){0, 0, side, side}, 0);
		SDL_FreeSurface(q->picture);
		*q = (Square){s, made_of};
	}
	drop_covers(&c);
	return q->picture;
}

/* The stage of each thing, as it was painted last, and which of them is on it. */
static struct {
	UIPicture pictures[SECTIONS + 1]; /* by what + 1 */
	int on, before;					  /* what; before: on its way out */
	bool open, leaves;
	int way; /* it has come from that side, 0: from below */
	uint32_t since;
	SDL_Surface* was; /* what is on it looked like that until it was painted again */
	uint32_t again;
} stage;

/* Painted anew. What is in sight now turns into it: a cover has come in, or another song. */
static void stage_painted(int what, uint64_t key, SDL_Surface* painted) {
	UIPicture* picture = &stage.pictures[what + 1];
	if (stage.open && stage.on == what && picture->surface && !UIHost_reducedMotion()) {
		UISprites_dropPicture(&stage.was);
		stage.was = picture->surface;
		picture->surface = NULL;
		stage.again = UIMotion_now();
	}
	UIPicture_done(picture, key, painted);
}

/* Large on glass, for a section without any cover. */
static void paint_sign(SDL_Surface* picture, Entry* e, SDL_Rect at) {
	SDL_Surface* glyph = glyph_of(e, UIKit_palette()->light);
	UIKit_drawPill(picture, at, UI_RADIUS_PICTURE);
	if (glyph)
		UIGlyphs_blitSmooth(glyph, picture, (SDL_Rect){at.x + (at.w - glyph->w) / 2, at.y + (at.h - glyph->h) / 2, glyph->w, glyph->h});
}

static SDL_Rect cover_place(void) {
	return (SDL_Rect){0, 0, home.stage.h, home.stage.h};
}

/* Lines beside the picture, in the middle of the room there is. What has nothing over its name has it at the same height as the others,
 * whatever comes under it: from one section to the next only the words change. */
static void paint_words(SDL_Surface* picture, SDL_Rect room, const char* over, const char* name, const char* about, const char* under) {
	const UIKitPalette* p = UIKit_palette();
	const bool fits = home_text_w(font.title, name) <= room.w; /* large, or smaller on two lines */
	TTF_Font* name_font = fits ? font.title : font.large;
	const int tiny = TTF_FontHeight(font.tiny), large = TTF_FontHeight(name_font), small = TTF_FontHeight(font.small), gap = DP(3);
	const int lines = fits || home_text_w(name_font, name) <= room.w ? 1 : 2, says = !about[0] ? 0 : home_text_w(font.small, about) <= room.w ? 1
																																			  : 2;
	const int most = large + gap * 2 + small * 2 + tiny;
	const int high = !over[0] && lines == 1 ? most : (over[0] ? tiny + gap : 0) + large * lines + (says ? gap + small * says : 0) + (under[0] ? gap + tiny : 0);
	int y = room.y + (room.h - high) / 2;
	home_text(picture, font.tiny, over, p->text2, room.x, y, room.w);
	y += over[0] ? tiny + gap : 0;
	y += UIApp_drawTextLines(picture, name_font, name, p->text, room.x, y, room.w, lines, 255) * large + gap;
	y += UIApp_drawTextLines(picture, font.small, about, p->text2, room.x, y, room.w, says, 255) * small + (says ? gap : 0);
	home_text(picture, font.tiny, under, p->text3, room.x, y, room.w);
}

/* ---- the songs that come after this one */

#define NEXT_MOST 4

static struct {
	struct {
		char name[200], by[128], path[512];
		int index;			/* in the queue */
		bool alone;			/* its name is all there is to say */
		SDL_Surface* cover; /* a share */
	} songs[NEXT_MOST];
	int count;
	int chosen; /* 1..count; 0: none, the row below has the focus */
	char chosen_path[512];
	unsigned stamp;
} next;

static void forget_next(void) {
	for (int i = 0; i < next.count; i++)
		SDL_FreeSurface(next.songs[i].cover);
	next.count = 0;
}

static int next_side(void) {
	return DP(27);
}

static void look_ahead(void) {
	static QueueSong tracks[NEXT_MOST];
	int index[NEXT_MOST];
	const bool chosen = next.chosen > 0;
	forget_next();
	next.chosen = 0;
	next.stamp = LocalPlay_stamp();
	if (home.mode != HOME_FIRST_NOW || home.track.source != PLAYBACK_SOURCE_LOCAL)
		return;
	const int count = LocalPlay_comesNext(tracks, index, NEXT_MOST), side = next_side(), radius = UI_RADIUS_THUMB;
	for (int i = 0; i < count; i++) {
		snprintf(next.songs[i].path, sizeof(next.songs[i].path), "%s", tracks[i].path);
		next.songs[i].index = index[i];
		if (chosen && !next.chosen && strcmp(next.chosen_path, tracks[i].path) == 0)
			next.chosen = i + 1; /* it goes along when another song has begun */
		char id[ONLINE_SONG_ID], file[96], url[96];
		SDL_Surface* cover = NULL;
		next.songs[i].by[0] = '\0';
		if (OnlineSong_id(tracks[i].path, id)) {
			OnlineSong_names(tracks[i].path, next.songs[i].name, sizeof(next.songs[i].name), next.songs[i].by, sizeof(next.songs[i].by));
			next.songs[i].alone = !next.songs[i].by[0];
			Online_picture(tracks[i].path, file, sizeof(file), url, sizeof(url));
			cover = Thumbs_look(file, url, side, radius);
		} else {
			const CoverInfo* info = Covers_look(tracks[i].path, side, radius);
			cover = !info ? NULL : info->image ? info->image
											   : folder_cover(tracks[i].path, side);
			if (info)
				snprintf(next.songs[i].by, sizeof(next.songs[i].by), "%s", info->artist);
			next.songs[i].alone = info && !info->artist[0]; /* while nobody knows there is room for the singer */
			name_of_song(tracks[i].path, next.songs[i].name, sizeof(next.songs[i].name));
		}
		next.songs[i].cover = cover ? UICover_share(cover) : NULL;
		next.count++;
	}
}

/* On the stage: how wide what plays is, and the place of a song beside it. */
static int short_width(void) {
	return home.stage.w * 43 / 100;
}

static SDL_Rect next_place(int i) {
	const int x = short_width() + DP(15), side = next_side(), top = TTF_FontHeight(font.tiny) + DP(6);
	const int words = TTF_FontHeight(font.small) + TTF_FontHeight(font.tiny), below = words > side ? (words - side + 1) / 2 : 0; /* they are taller than the cover */
	return (SDL_Rect){x, top + (home.stage.h - top - side - below) * i / (NEXT_MOST - 1), home.stage.w - x, side};
}

static void paint_next(SDL_Surface* picture) {
	const UIKitPalette* p = UIKit_palette();
	const int tiny = TTF_FontHeight(font.tiny), small = TTF_FontHeight(font.small), side = next_side();
	const SDL_Rect room = next_place(0);
	const int x = room.x + side + DP(7), w = room.x + room.w - x;
	home_text(picture, font.tiny, T("UP NEXT"), p->text2, room.x, 0, room.w);
	for (int i = 0; i < next.count; i++) {
		const SDL_Rect at = {room.x, next_place(i).y, side, side};
		SDL_Surface* note = next.songs[i].cover ? NULL : Icon_get(ICON_SONG, p->light);
		if (next.songs[i].cover) {
			UICover_paint(picture, next.songs[i].cover, at, UI_RADIUS_THUMB);
		} else {
			UIEffects_drawTint(picture, at, UI_RADIUS_THUMB, p->tint[0], p->tint[1], p->tint[2], 40, false);
			if (note)
				UIGlyphs_blitSmooth(note, picture, (SDL_Rect){at.x + side / 4, at.y + side / 4, side / 2, side / 2});
		}
		const int y = at.y + (side - small - (next.songs[i].alone ? 0 : tiny)) / 2;
		home_text(picture, font.small, next.songs[i].name, p->text, x, y, w);
		home_text(picture, font.tiny, next.songs[i].by, p->text3, x, y + small, w);
	}
}

/* What plays, in short: its cover, its name and how far it is. */
static void paint_in_short(SDL_Surface* picture) {
	const PlaybackSnapshot* t = &home.track;
	const UIKitPalette* p = UIKit_palette();
	const int w = short_width(), h = home.stage.h, large = TTF_FontHeight(font.large), small = TTF_FontHeight(font.small);
	const char* title = t->title[0] ? t->title : T("Unknown title");
	const int lines = home_text_w(font.large, title) > w ? 2 : 1, bar_h = DP(2) > 2 ? DP(2) : 2;
	const int words = large * lines + small + DP(6) + bar_h; /* it ends where the songs beside it do */
	const int side = h - words - DP(5) < w ? h - words - DP(5) : w;
	TrackArtwork artwork = home_artwork();
	home.cover = (SDL_Rect){0, 0, side, side};
	if (artwork.picture)
		UICover_paint(picture, artwork.picture, home.cover, UI_RADIUS_PICTURE);
	else
		UIEffects_drawTint(picture, home.cover, UI_RADIUS_PICTURE, 0, 0, 0, 60, false);
	end_track_artwork(&artwork);
	int y = side + DP(5);
	y += UIApp_drawTextLines(picture, font.large, title, p->text, 0, y, w, lines, 255) * large;
	home_text(picture, font.small, t->secondary_title, p->text2, 0, y, w);
	home.rail = (SDL_Rect){0, y + small + DP(6), w, bar_h};
	paint_next(picture);
}

static void paint_track(SDL_Surface* picture, SDL_Rect room) {
	const PlaybackSnapshot* t = &home.track;
	const int th = TTF_FontHeight(font.tiny), bar_h = DP(2) > 2 ? DP(2) : 2, foot = room.y + room.h - DP(2);
	const bool resume = home.mode == HOME_FIRST_LAST;
	char at[64] = "";
	home.in_short = next.count > 0;
	if (home.in_short) {
		paint_in_short(picture);
		return;
	}
	TrackArtwork artwork = home_artwork();
	home.cover = cover_place();
	if (artwork.picture)
		UICover_paint(picture, artwork.picture, home.cover, UI_RADIUS_PICTURE);
	else
		UIEffects_drawTint(picture, home.cover, UI_RADIUS_PICTURE, 0, 0, 0, 60, false);
	end_track_artwork(&artwork);
	home.rail = (SDL_Rect){room.x, foot - th - DP(4) - bar_h, room.w, bar_h};
	if (home_has_timeline())
		room.h = home.rail.y - room.y;
	if (resume && t->position_ms >= 1000) {
		char time[16];
		home_format_time(time, sizeof(time), t->position_ms);
		snprintf(at, sizeof(at), T("Stopped at %s"), time);
	}
	paint_words(picture, room, resume ? T("CONTINUE") : t->state == PLAYBACK_STATE_STOPPED ? T("STOPPED")
													: home_waits()						   ? T("PAUSED")
													: t->source == PLAYBACK_SOURCE_RADIO   ? T("LIVE RADIO")
													: t->source == PLAYBACK_SOURCE_PODCAST ? T("PODCAST")
													: t->source == PLAYBACK_SOURCE_PHONE   ? T("FROM A PHONE")
																						   : T("NOW PLAYING"),
				t->title[0] ? t->title : T("Unknown title"), t->secondary_title, at);
}

static uint64_t track_key(void) {
	const PlaybackSnapshot* t = &home.track;
	char rest[64];
	uint64_t key = UISprites_key(UISprites_key(UISprites_key(UILanguage_stamp() << 2 | 1, t->title), t->secondary_title), home.artwork_id);
	for (int i = 0; i < next.count; i++) {
		key = UISprites_key(UISprites_key(key, next.songs[i].name), next.songs[i].by);
		key = next.songs[i].cover ? some_of(key, next.songs[i].cover) : key;
	}
	/* in short it does not say that it is paused: the hints do */
	snprintf(rest, sizeof(rest), "%d %d %d %d", home.mode, (int)t->source, next.count ? 0 : (int)t->state, home_has_timeline());
	return UISprites_key(key, rest);
}

/* The room in the colours of what plays, with the player's own key, so opening the player later finds it. */
static void set_track_room(void) {
	TrackArtwork artwork = home_artwork();
	if (artwork.picture) {
		UIArtworkKey key;
		track_artwork_key(&artwork, &key);
		UIEffects_primeBackdrop(home.screen, artwork.picture, &key);
	}
	end_track_artwork(&artwork);
}

/* The room behind the page takes the colours of what comes on the stage: before the page is begun, for that
 * paints the room. A section without a picture leaves it to what plays. */
static void set_room(int what) {
	SDL_Surface* square = what == TRACK ? NULL : square_of(what, cover_place().w);
	if (!square && home.mode != HOME_FIRST_NOTHING) {
		set_track_room();
	} else if (square) {
		UIArtworkKey key;
		char id[24];
		snprintf(id, sizeof(id), "%016llx", (unsigned long long)squares[what].made_of);
		UIArtworkKey_build(&key, "home", sections[what].name, id, square);
		UIEffects_primeBackdrop(home.screen, square, &key);
	}
}

/* Puts it on the stage, painted anew if it has changed. */
static void set_stage(int what) {
	const SDL_Rect cover = cover_place(), all = {0, 0, home.stage.w, home.stage.h};
	const SDL_Rect room = {cover.w + DP(12), 0, all.w - cover.w - DP(12), all.h};
	UIPicture* picture = &stage.pictures[what + 1];
	if (what == TRACK) {
		look_ahead();
		const uint64_t key = track_key();
		SDL_Surface* s = UIPicture_begin(picture, key, all.w, all.h);
		if (s) {
			UISprites_dropPicture(&home.line); /* its rail may have another length */
			paint_track(s, room);
			stage_painted(what, key, s);
		}
	} else {
		char news[320];
		SDL_Surface* square = square_of(what, cover.w);
		say_news(what, news, sizeof(news));
		const uint64_t key = UISprites_key(UISprites_key(UILanguage_stamp() << 2 | 2, sections[what].name), news) ^ (square ? squares[what].made_of : 0);
		SDL_Surface* s = UIPicture_begin(picture, key, all.w, all.h);
		if (s) {
			if (square)
				UICover_paint(s, square, cover, UI_RADIUS_PICTURE);
			else
				paint_sign(s, &sections[what], cover);
			paint_words(s, room, "", T(sections[what].name), T(sections[what].about), news);
			stage_painted(what, key, s);
		}
	}
	if (stage.open && stage.on == what)
		return;
	UISprites_dropPicture(&stage.was);
	stage.leaves = stage.open;
	stage.before = stage.on;
	stage.way = !stage.open ? 0 : what > stage.on ? 1
												  : -1;
	stage.on = what;
	stage.open = true;
	stage.since = UIMotion_now();
}

/* The time played at the left, what is left at the right. */
static void paint_times(void) {
	home.second = home.track.position_ms / 1000;
	if (!home_has_timeline() || home.rail.w <= 0 || home.in_short)
		return;
	const UIKitPalette* p = UIKit_palette();
	char played[16], left[17] = "-";
	home_format_time(played, sizeof(played), home.track.position_ms);
	home_format_time(left + 1, sizeof(left) - 1, home.track.duration_ms - home.track.position_ms);
	SDL_Surface* times = UISprites_beginPicture(home.rail.w, TTF_FontHeight(font.tiny));
	if (!times)
		return;
	const int w = home_text_w(font.tiny, left);
	home_text(times, font.tiny, played, p->text, 0, 0, times->w / 2);
	home_text(times, font.tiny, left, p->text2, times->w - w, 0, w + 1);
	UISprites_endPicture(times);
	UISprites_updatePicture(&home.times, times);
}

static void list_track(SDL_Point at, float strength) {
	if (stage.on == TRACK)
		UICoverFlight_offer((SDL_Rect){at.x + home.cover.x, at.y + home.cover.y, home.cover.w, home.cover.h});
	if (!home_has_timeline() || home.rail.w <= 0)
		return;
	const UIKitPalette* p = UIKit_palette();
	const SDL_Rect rail = {at.x + home.rail.x, at.y + home.rail.y, home.rail.w, home.rail.h};
	if (!home.line)
		home.line = UISprites_roundRect(rail.w, rail.h, (float)rail.h * 0.5f, 0xFFFFFFu, 1.0f);
	if (!home.times && !home.in_short)
		paint_times();
	if (!home.line)
		return;
	const float progress = (float)home.track.position_ms / (float)home.track.duration_ms;
	const int fill = (int)((float)rail.w * (progress < 0.0f ? 0.0f : progress > 1.0f ? 1.0f
																					 : progress));
	GpuTexture* line = Gpu_texture(home.line);
	Gpu_addTinted(line, NULL, &rail, (Uint8)(200.0f * strength), p->progress_track, NULL);
	const SDL_Rect played = {0, 0, fill, rail.h}, played_at = {rail.x, rail.y, fill, rail.h};
	if (fill > 0)
		Gpu_addTinted(line, &played, &played_at, (Uint8)(255.0f * strength), p->progress_fill, NULL);
	if (home.times && !home.in_short)
		UISprites_add(home.times, NULL, (SDL_Rect){rail.x, rail.y + rail.h + DP(4), rail.w, home.times->h}, strength, NULL);
}

/* The words lie nearer than the picture: on the way they are further off, and are there with it. */
static void add_stage(SDL_Surface* s, int what, SDL_Point at, int nearer, float strength) {
	const int w = what == TRACK && home.in_short ? short_width() + DP(6) : home.stage.h + DP(5);
	UISprites_add(s, &(SDL_Rect){0, 0, w, s->h}, (SDL_Rect){at.x, at.y, w, s->h}, strength, NULL);
	UISprites_add(s, &(SDL_Rect){w, 0, s->w - w, s->h}, (SDL_Rect){at.x + w + nearer, at.y, s->w - w, s->h}, strength, NULL);
}

static void list_one(int what, float x, float y, float strength) {
	const SDL_Point at = {home.stage.x + (int)lroundf(x), home.stage.y + (int)lroundf(y)};
	const int nearer = (int)lroundf(x * 0.9f);
	SDL_Surface* s = stage.pictures[what + 1].surface;
	if (!s || strength <= 0.0f)
		return;
	add_stage(s, what, at, nearer, strength);
	if (what == stage.on && stage.was) {
		const float t = (float)(UIMotion_now() - stage.again) / (float)TURN_MS;
		if (t < 1.0f)
			add_stage(stage.was, what, at, nearer, strength * (1.0f - t));
		else
			UISprites_dropPicture(&stage.was);
		UISprites_again();
	}
	if (what == TRACK)
		list_track(at, strength);
}

/* The one goes to its side and is gone soon; then the other one comes from the other side. Their words
 * would only be in each other's way. */
static void list_stage(void) {
	if (!stage.open)
		return;
	const float t = UIHost_reducedMotion() ? 1.0f : fminf(1.0f, (float)(UIMotion_now() - stage.since) / (float)TURN_MS);
	const float in = UIMotion_ease(UI_EASE_OUT_CUBIC, stage.leaves ? fmaxf(0.0f, (t - GONE) / (1.0f - GONE)) : t);
	const float away = (float)UI_ENTER_SLIDE * (float)stage.way;
	if (stage.leaves && t < GONE)
		list_one(stage.before, -away * t / GONE * 0.5f, 0.0f, 1.0f - t / GONE);
	list_one(stage.on, away * (1.0f - in), stage.way ? 0.0f : (1.0f - in) * (float)UI_ENTER_RISE, in);
	if (t < 1.0f)
		UISprites_again();
}

bool Home_tick(void) {
	PlaybackSnapshot now;
	if (home.mode != HOME_FIRST_NOW || stage.on != TRACK ||
		!PlaybackService_readInterpolatedSnapshot(PlaybackService_global(), &now) ||
		now.position_ms / 1000 == home.second)
		return false;
	home.track.position_ms = now.position_ms;
	home.track.duration_ms = now.duration_ms;
	paint_times();
	return true;
}

/* ------------------------------------------------------------------ the buttons */

/* The pane of the row lies under the chosen song. */
static void place_pane(void) {
	const int pad = DP(4);
	const SDL_Rect at = next_place(next.chosen - 1);
	dock.elsewhere = stage.on != TRACK || !next.chosen ? (SDL_Rect){0} : (SDL_Rect){home.stage.x + at.x - pad, home.stage.y + at.y - pad, at.w + pad * 2, at.h + pad * 2};
}

bool Home_handleInput(RowListAction* act) {
	const int chosen = next.chosen, selected = dock.selected;
	const int way = Keys_repeats(KEYS_DOWN) ? 1 : Keys_repeats(KEYS_UP) ? -1
																		: 0;
	const bool songs = stage.open && stage.on == TRACK && next.count > 0;
	*act = (RowListAction){ROWLIST_NONE, dock.selected, 0};
	if (songs && way) {
		/* round, with the row as the place between the last one and the first */
		next.chosen = (chosen + way + next.count + 1) % (next.count + 1);
	} else if (songs && chosen && Keys_wentDown(KEYS_B)) {
		next.chosen = 0;
	} else if (songs && chosen && Keys_wentDown(KEYS_A)) {
		/* the queue may have changed since it was painted: then this is another one */
		if (next.stamp == LocalPlay_stamp())
			(void)LocalPlay_playAt(next.songs[chosen - 1].index);
		next.chosen = 0;
		return true;
	} else if (songs && chosen && Keys_wentDown(KEYS_X)) {
		/* the page's, and the hints of a song do not name it */
	} else {
		*act = UIDock_handleInput(&dock);
		if (dock.selected != selected)
			next.chosen = 0;
	}
	if (next.chosen)
		snprintf(next.chosen_path, sizeof(next.chosen_path), "%s", next.songs[next.chosen - 1].path);
	return next.chosen != chosen || dock.selected != selected;
}

/* ------------------------------------------------------------------ the row */

static uint64_t entry_key(void* ctx, int place) {
	(void)ctx;
	return UISprites_key(3, entry_of(what_of(place))->glyph);
}

static void paint_entry(void* ctx, SDL_Surface* picture, int place, SDL_Rect rect) {
	(void)ctx;
	SDL_Surface* glyph = glyph_of(entry_of(what_of(place)), UIKit_palette()->light);
	const int size = DP(18);
	if (glyph)
		UIGlyphs_blitSmooth(glyph, picture, (SDL_Rect){rect.x + (rect.w - size) / 2, rect.y + (rect.h - size) / 2, size, size});
}

/* ------------------------------------------------------------------ the page */

static void home_drop(void) {
	UISprites_dropPicture(&home.line);
	UISprites_dropPicture(&home.times);
	for (int i = 0; i < SECTIONS + 1; i++)
		UIPicture_drop(&stage.pictures[i]);
	UISprites_dropPicture(&stage.was);
	forget_next();
	stage.open = stage.leaves = false;
}

void Home_open(void) {
	next.chosen = 0;
	next.chosen_path[0] = '\0';
	places_known = false;
}

/* What plays, or did. */
static void home_read_track(SDL_Surface* screen, int mode) {
	PlaybackSnapshot* t = &home.track;
	ResumePlace last;
	memset(t, 0, sizeof(*t));
	home.mode = mode;
	home.screen = screen;
	home.artwork_id[0] = '\0';
	if (mode == HOME_FIRST_NOW) {
		(void)PlaybackService_readInterpolatedSnapshot(PlaybackService_global(), t);
	} else if (mode == HOME_FIRST_LAST && Resume_place(&last)) {
		t->source = PLAYBACK_SOURCE_LOCAL;
		t->position_ms = last.position_ms;
		snprintf(t->uri, sizeof(t->uri), "%s", last.path);
		snprintf(t->title, sizeof(t->title), "%s", last.name);
		if (OnlineSong_is(t->uri))
			OnlineSong_names(t->uri, t->title, sizeof(t->title), t->secondary_title, sizeof(t->secondary_title));
	}
	if (mode == HOME_FIRST_NOTHING)
		return;
	if (t->source == PLAYBACK_SOURCE_RADIO) { /* the station before its song, as on its page */
		const char* name = track_cover_name(t);
		RadioWords words;
		Radio_words(&words);
		snprintf(t->title, sizeof(t->title), "%s", name[0] ? name : words.name);
		snprintf(t->secondary_title, sizeof(t->secondary_title), "%s", words.title[0] ? words.title : words.artist);
		snprintf(t->album, sizeof(t->album), "%s", words.title[0] ? words.artist : "");
	}
	TrackArtwork artwork = home_artwork();
	if (artwork.picture)
		snprintf(home.artwork_id, sizeof(home.artwork_id), "%s", artwork.id);
	end_track_artwork(&artwork);
	if (mode == HOME_FIRST_LAST && !OnlineSong_is(t->uri))
		(void)Covers_names(t->uri, t->title, sizeof(t->title), t->secondary_title, sizeof(t->secondary_title));
	paint_times();
}

void Home_render(SDL_Surface* screen, StatusSign show_setting, const char* toast_message, uint32_t toast_time, int first_item_mode) {
	static const UICarouselCards entries = {.key = entry_key, .paint = paint_entry};
	SDL_Rect places[UI_DOCK_MOST];
	home.mode = first_item_mode;
	const int count = lay_out(screen, places);
	if (!dock.initialized)
		UIDock_reset(&dock, count);
	if (dock.count != count)
		UIDock_setCount(&dock, count);
	home_read_track(screen, first_item_mode);
	if (!places_known)
		look_through_card();
	const int what = what_of(dock.selected);
	/* the pictures of the others, before they are asked for; the one on the stage comes last, for that is
	 * whom the card answers first */
	for (int i = 0; more_known && i < SECTIONS; i++)
		if (i != what)
			(void)square_of(i, cover_place().w);
	set_room(what);
	UIApp_beginPage(screen, APP_NAME, show_setting);
	UIEffects_keepRoomSmall(); /* it changes with every step */
	UIPlayerLayers_registerRelease(home_drop);
	set_stage(what);
	place_pane();
	char* idle[] = {"B", "EXIT", "X", "SEARCH", "A", "OPEN", NULL};
	char* song[] = {"B", "BACK", "A", "PLAY", NULL};
	char* loaded[] = {"B", "EXIT", "X", "SEARCH", "Y", home_waits() ? "PLAY" : home.track.live ? "STOP"
																							   : "PAUSE",
					  "A", "OPEN", NULL};
	UIApp_renderDock(&dock, screen, places, UI_RADIUS_PANE, &entries,
					 dock.elsewhere.w ? song : first_item_mode == HOME_FIRST_NOW ? loaded
																				 : idle);
	UISprites_show(list_stage, UI_SPRITES_CARDS); /* over the row's pane */
	UIKit_renderToast(screen, toast_message, toast_time);
}
