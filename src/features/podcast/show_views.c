#include "show_views.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "platform/platform.h"
#include "covers.h"
#include "music_icons.h"
#include "name_cover.h"
#include "feeds.h"
#include "thumbs.h"
#include "ui_app_theme.h"
#include "ui_utils.h"
#include "youtube_podcast.h"
#include "nxui/app/ui_carousel.h"
#include "nxui/app/ui_cover.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_sprites.h"

#define BEGUN_SHOWN 2
#define PATH 768

// ------------------------------------------------------------------ pictures

/* Where the picture of a show is kept, and where it is from; a channel without one has its latest film's. */
static void files_of(const Show* show, char* file, char* other, char* other_url, size_t url_size) {
	other[0] = other_url[0] = '\0';
	if (show->kind == SHOW_PODCAST) {
		char folder[512];
		Feeds_folder(show->id, folder, sizeof(folder));
		snprintf(file, PATH, "%s/artwork.jpg", folder);
		return;
	}
	YTP_channelAvatarPath(show->id, file, PATH);
	if (show->latest[0]) {
		YTP_thumbCachePath(show->latest, other, PATH);
		YTP_episodeThumbUrl(show->latest, other_url, (int)url_size);
	}
}

static SDL_Surface* picture_of(const Show* show, int size, int radius) {
	char file[PATH], other[PATH], other_url[256];
	files_of(show, file, other, other_url, sizeof(other_url));
	return Thumbs_lookEither(file, show->picture_url, other, other_url, size, radius);
}

SDL_Surface* Show_picture(const Show* show, int size) {
	return picture_of(show, size, size / 8);
}

/* Until the card has answered the glass alone, for a cover that turns into another one looks like a mistake. */
SDL_Surface* Show_shelfPicture(const Show* show, int size, int radius) {
	char file[PATH], other[PATH], other_url[256];
	SDL_Surface* picture = picture_of(show, size, radius);
	files_of(show, file, other, other_url, sizeof(other_url));
	return picture || !Covers_known(file, size, radius) ? picture : NameCover_get(show->title, NULL, size, radius);
}

/* An episode has its show's, a film its own. */
static SDL_Surface* episode_picture(const Episode* episode, int size) {
	Show show;
	if (episode->kind == SHOW_CHANNEL) {
		char file[PATH], url[256];
		YTP_thumbCachePath(episode->id, file, sizeof(file));
		YTP_episodeThumbUrl(episode->id, url, sizeof(url));
		return Thumbs_look(file, url, size, size / 8);
	}
	return Shows_get(Shows_find(episode->kind, episode->show), &show) ? Show_picture(&show, size) : NULL;
}

void Episode_artwork(const Episode* episode, char* file, size_t size) {
	char path[PATH], other[PATH], url[256];
	Show show;
	path[0] = '\0';
	if (episode->kind == SHOW_CHANNEL) {
		YTP_thumbCachePath(episode->id, path, sizeof(path));
		YTP_episodeThumbUrl(episode->id, url, sizeof(url));
		Thumbs_want(path, url);
	} else if (Shows_get(Shows_find(episode->kind, episode->show), &show)) {
		files_of(&show, path, other, url, sizeof(url));
		Thumbs_want(path, show.picture_url);
	}
	snprintf(file, size, "%s", strlen(path) < size ? path : "");
}

// ------------------------------------------------------------------ the shelves

static UICarousel begun_shelf, shows_shelf;
static int row_place[2]; /* each row remembers where it was left */

int ShowShelves_begun(void) {
	const int count = Begun_count();
	return count > BEGUN_SHOWN ? BEGUN_SHOWN : count;
}

int ShowShelves_navigate(int selected, bool* moved) {
	const int begun = ShowShelves_begun(), shows = Shows_count(), total = begun + shows;
	*moved = false;
	if (total <= 0)
		return 0;
	selected = selected < 0 ? 0 : selected >= total ? total - 1
													: selected;
	int row = selected < begun ? 0 : 1, at = row ? selected - begun : selected, count = row ? shows : begun;
	if (Keys_repeats(KEYS_LEFT))
		at--;
	else if (Keys_repeats(KEYS_RIGHT))
		at++;
	else if ((Keys_repeats(KEYS_UP) || Keys_repeats(KEYS_DOWN)) && begun > 0 && shows > 0) {
		row_place[row] = at;
		row = 1 - row;
		count = row ? shows : begun;
		at = row_place[row];
	}
	at = at < 0 ? 0 : at >= count ? count - 1
								  : at;
	row_place[row] = at;
	const int next = row ? begun + at : at;
	*moved = next != selected;
	return next;
}

static uint64_t begun_key(void* unused, int i) {
	Episode episode;
	(void)unused;
	if (!Begun_get(i, &episode))
		return 0;
	const uint64_t key = UISprites_key(UISprites_key(UILanguage_stamp(), episode.title), episode.show_title);
	return UISprites_keyPicture(key, episode_picture(&episode, DP(84)));
}

static void begun_card(void* unused, SDL_Surface* picture, int i, SDL_Rect card) {
	Episode episode;
	(void)unused;
	if (!Begun_get(i, &episode))
		return;
	const UIKitPalette* p = UIKit_palette();
	const int inset = card.h / 10, art = card.h - inset * 2, size = DP(84);
	int x = card.x + inset;
	SDL_Surface* cover = episode_picture(&episode, size);
	UICover_paint(picture, cover ? cover : NameCover_get(episode.show_title, NULL, size, size / 8), (SDL_Rect){x, card.y + inset, art, art}, art / 8);
	x += art + inset;
	const int room = card.x + card.w - x - inset, sh = TTF_FontHeight(font.small);
	TTF_Font* f = TTF_FontHeight(font.medium) + sh > card.h - DP(4) ? font.small : font.medium;
	const int th = TTF_FontHeight(f), y = card.y + (card.h - th - sh) / 2;
	char text[320];
	snprintf(text, sizeof(text), "%s" UIKit_META_SEP "%s", T("Continue"), episode.show_title); /* no line above the shelf: the card says it */
	UIApp_drawTextFit(picture, f, episode.title, p->text, x, y, room);
	UIApp_drawTextFit(picture, font.small, text, p->text2, x, y + th, room);
}

static uint64_t show_key(void* unused, int i) {
	Show show;
	(void)unused;
	if (!Shows_get(i, &show))
		return 0;
	return UISprites_keyPicture(UISprites_key((uint64_t)show.fresh << 8 | UILanguage_stamp(), show.title), Show_shelfPicture(&show, DP(84), DP(84) / 8));
}

static int badge(SDL_Surface* picture, const char* label, int right, int y) {
	SDL_Surface* text = Text_render(font.tiny, label, (SDL_Color){255, 255, 255, 255});
	if (!text)
		return 0;
	const int h = text->h + DP(2), w = text->w + DP(5) * 2;
	UIKit_fillRoundedRect(picture, (SDL_Rect){right - w, y, w, h}, h / 2, Look_accent());
	SDL_BlitSurface(text, NULL, picture, &(SDL_Rect){right - w + DP(5), y + DP(1)});
	SDL_FreeSurface(text);
	return w;
}

static void show_card(void* unused, SDL_Surface* picture, int i, SDL_Rect card) {
	const int inset = card.h / 18;
	const SDL_Rect art = {card.x + inset, card.y + inset, card.w - inset * 2, card.h - inset * 2};
	Show show;
	char label[24];
	(void)unused;
	if (!Shows_get(i, &show))
		return;
	UICover_paint(picture, Show_shelfPicture(&show, DP(84), DP(84) / 8), art, art.h / 8);
	snprintf(label, sizeof(label), T("%d new"), show.fresh);
	if (show.fresh > 0)
		badge(picture, label, art.x + art.w - inset, art.y + inset);
}

static void show_caption(void* unused, int i, const char** title, const char** subtitle) {
	static Show show;
	static char text[96];
	char fresh[32];
	(void)unused;
	if (!Shows_get(i, &show))
		return;
	if (show.episodes > 0)
		snprintf(text, sizeof(text), TN(show.episodes, "%d episode", "%d episodes"), show.episodes);
	else
		snprintf(text, sizeof(text), "%s", Shows_isRefreshing() ? T("Refreshing...") : show.by);
	if (show.fresh > 0) {
		const size_t used = strlen(text);
		snprintf(fresh, sizeof(fresh), T("%d new"), show.fresh);
		snprintf(text + used, sizeof(text) - used, UIKit_META_SEP "%s", fresh);
	}
	*title = show.title;
	*subtitle = text;
}

void ShowShelves_paint(SDL_Surface* screen, int selected) {
	static const UICarouselCards begun_cards = {.key = begun_key, .paint = begun_card};
	static const UICarouselCards show_cards = {.key = show_key, .paint = show_card, .caption = show_caption};
	const int begun = ShowShelves_begun(), shows = Shows_count(), row = selected < begun ? 0 : 1;
	if (!begun_shelf.initialized) {
		UICarousel_reset(&begun_shelf, begun, NULL);
		UICarousel_reset(&shows_shelf, shows, NULL);
	}
	if (begun_shelf.count != begun)
		UICarousel_setCount(&begun_shelf, begun);
	if (shows_shelf.count != shows)
		UICarousel_setCount(&shows_shelf, shows);
	UICarousel_select(row ? &shows_shelf : &begun_shelf, row ? selected - begun : selected);
	row_place[row] = row ? selected - begun : selected;

	const int bottom = screen->h - DP(DP_EDGE + DP_KEYCAP + DP_KEYCAP_ROOM + 8);
	SDL_Rect area = {0, DP(DP_EDGE + DP_PILL + 1), screen->w, 0};
	if (begun > 0) {
		const UICarouselRowStyle style = {
			.card_h = DP(44), .aspect = (float)(screen->w * 80 / 100) / (float)DP(44), .focused = row == 0};
		area.y += UICarousel_showRow(&begun_shelf, area, &style, &begun_cards) + DP(8);
	}
	if (shows > 0) {
		UICarouselRowStyle style = {.aspect = 1.0f, .focused = row == 1, .caption_font = font.medium};
		const int room = bottom - area.y - UICarousel_rowHeight(&style); /* the caption and the margins */
		style.card_h = room > DP(120) ? DP(120) : room < DP(40) ? DP(40)
																: room;
		UICarousel_showRow(&shows_shelf, area, &style, &show_cards);
	}
}

// ------------------------------------------------------------------ rows

/* "48m left" or its length, "Played", and when it came out */
static void facts_of(const Episode* episode, char* out, size_t size) {
	char day[32];
	out[0] = '\0';
	if (episode->progress < 0)
		snprintf(out, size, "%s", T("Played"));
	else if (episode->progress > 0 && episode->seconds > 0)
		UIKit_formatTimeLeft(out, size, episode->seconds - episode->progress);
	else if (episode->seconds > 0 && size >= 16)
		Small_time(out, size, episode->seconds);
	format_day(day, sizeof(day), (time_t)episode->when);
	if (day[0]) {
		const size_t used = strlen(out);
		snprintf(out + used, size - used, "%s%s", used ? UIKit_META_SEP : "", day);
	}
}

void Episode_row(const Episode* episode, bool pictures, UIMediaRow* row) {
	static char text[360];
	char facts[96];
	int percent;
	const EpisodePlace place = Episode_place(episode, &percent);
	const bool light = UIKit_palette()->light;
	row->title = episode->title;
	row->text = text;
	row->pictures = pictures;
	row->picture = pictures ? episode_picture(episode, UIApp_mediaPictureSide()) : NULL;
	row->done = episode->progress < 0;
	row->marks[0] = row->done ? Icon_get(ICON_DONE, light) : NULL;
	if (place == EPISODE_COMES) {
		row->has_progress = true;
		row->progress = (float)percent / 100.0f;
		snprintf(text, sizeof(text), "%d%%", percent);
		return;
	}
	facts_of(episode, facts, sizeof(facts));
	snprintf(text, sizeof(text), "%s%s%s", pictures ? episode->show_title : "", pictures && facts[0] ? UIKit_META_SEP : "", facts);
	row->chip = place == EPISODE_WAITS ? "WAITING" : place == EPISODE_FAILED ? "FAILED"
												 : place == EPISODE_ON_CARD	 ? "SAVED"
												 : episode->fresh			 ? "New"
																			 : NULL;
	row->has_progress = !row->chip && episode->progress > 0 && episode->seconds > 0;
	row->progress = row->has_progress ? (float)episode->progress / (float)episode->seconds : 0.0f;
}

void FoundShow_row(const FoundShow* found, UIMediaRow* row) {
	static char text[200];
	char file[PATH];
	const int size = UIApp_mediaPictureSide(), index = Shows_indexOf(found);
	if (found->kind == SHOW_CHANNEL)
		YTP_channelAvatarPath(found->id, file, sizeof(file));
	else
		snprintf(file, sizeof(file), CARD_PATH "/.cache/podcast/%s.jpg", found->id);
	if (index < 0) /* most of these are never seen again */
		snprintf(file, sizeof(file), APP_TMP "/show-%s.jpg", found->id);
	snprintf(text, sizeof(text), "%s%s%s", found->by, found->by[0] ? UIKit_META_SEP : "", found->kind == SHOW_CHANNEL ? "YouTube" : "Podcast");
	row->title = found->title;
	row->text = text;
	row->chip = index >= 0 ? "FOLLOWED" : NULL;
	row->pictures = true;
	row->picture = found->id[0] ? Thumbs_look(file, found->picture_url, size, size / 8) : NULL;
}
