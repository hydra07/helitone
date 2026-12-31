#include "ui_radio.h"

#include <stdio.h>
#include <string.h>

#include "platform/platform.h"
#include "net_cover.h"
#include "name_cover.h"
#include "radio.h"
#include "station_lists.h"
#include "ui_app_theme.h"
#include "ui_player.h"
#include "playback/playback_service.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_media_rows.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_tokens.h"

typedef enum { STOPPED,
			   CONNECTS,
			   FILLS,
			   PLAYS,
			   FAILED } State;

static State radio_state(void) {
	PlaybackSnapshot playing;
	if (!PlaybackService_readSnapshot(PlaybackService_global(), &playing) || playing.source != PLAYBACK_SOURCE_RADIO)
		return STOPPED;
	switch (playing.state) {
	case PLAYBACK_STATE_LOADING:
		return CONNECTS;
	case PLAYBACK_STATE_BUFFERING:
	case PLAYBACK_STATE_SEEKING:
		return FILLS;
	case PLAYBACK_STATE_PLAYING:
		return PLAYS;
	case PLAYBACK_STATE_ERROR:
		return FAILED;
	default:
		return STOPPED;
	}
}

static const char* on_air_url(void) {
	const State state = radio_state();
	return state == STOPPED || state == FAILED ? "" : Radio_url();
}

static void join(char* out, size_t size, const char* a, const char* b) {
	snprintf(out, size, "%s%s%s", a, a[0] && b[0] ? UIKit_META_SEP : "", b);
}

/* ------------------------------------------------------------- the stations */

/* No station has a picture of its own: it gets the one its player page shows. */
static void set_station(UIMediaRow* row, const char* name, const char* about) {
	row->pictures = true;
	row->picture = NameCover_get(name, NULL, UIApp_mediaPictureSide(), UI_RADIUS_THUMB);
	row->title = name;
	row->text = about;
}

typedef struct {
	const Station* stations;
	const char* on_air;
} StationRows;

static void station_row(void* ctx, int i, UIMediaRow* row) {
	static char about[256];
	const StationRows* rows = ctx;
	const Station* s = &rows->stations[i];
	join(about, sizeof(about), s->genre, s->about);
	set_station(row, s->name, about);
	row->chip = rows->on_air[0] && strcmp(s->url, rows->on_air) == 0 ? "ON AIR" : NULL;
}

void RadioUI_stations(SDL_Surface* screen, StatusSign sign, int selected, int* first) {
	const Station* stations;
	const int count = OwnStations_all(&stations);
	UIApp_beginPage(screen, "Online Radio", sign);
	if (count == 0) {
		UIKit_renderEmptyPage(screen, UI_GLYPH_RADIO, "No stations saved", "Find some in a list of countries",
							  (char*[]){"B", "BACK", "Y", "ADD STATIONS", NULL});
		return;
	}
	StationRows rows = {stations, on_air_url()};
	const UIMediaList list = {.id = stations, .count = count, .selected = selected, .first = first, .row = station_row, .ctx = &rows, .hints = rows.on_air[0] ? (char*[]){"B", "BACK", "X", "NOW PLAYING", "Y", "ADD", "A", "PLAY", NULL} : (char*[]){"B", "BACK", "Y", "ADD", "A", "PLAY", NULL}};
	UIApp_renderMediaList(screen, &list);
}

/* ------------------------------------------------------------- on the air */

/* What the page says about the stream, and what it said last. */
typedef struct {
	State state;
	int bitrate, buffer; /* the buffer in steps of a twentieth */
	char title[256], artist[256];
	bool fetching;
} StreamWords;
static StreamWords said;

static StreamWords stream_words(void) {
	StreamWords w = {0}; /* all of it, for memcmp */
	RadioWords words;
	Radio_words(&words);
	w.state = radio_state();
	w.bitrate = words.kbps;
	w.buffer = (int)(Radio_ahead() * 20.0f + 0.5f);
	snprintf(w.title, sizeof(w.title), "%s", words.title);
	snprintf(w.artist, sizeof(w.artist), "%s", words.artist);
	w.fetching = NetCover_isLooking();
	return w;
}

bool RadioUI_changed(void) {
	const StreamWords now = stream_words();
	return memcmp(&now, &said, sizeof(now)) != 0;
}

static void describe_stream(char* out, size_t size, bool tuning) {
	if (tuning || said.state == CONNECTS)
		snprintf(out, size, "%s", T("Connecting"));
	else if (said.state == FILLS)
		snprintf(out, size, "%s", T("Loading"));
	else if (said.state == STOPPED)
		snprintf(out, size, "%s", T("Stopped"));
	else if (said.state == FAILED)
		snprintf(out, size, "%s", T("No connection"));
	else if (said.bitrate > 0)
		snprintf(out, size, "%d kbps", said.bitrate);
	else
		snprintf(out, size, "%s", T("On air"));
}

void RadioUI_onAir(SDL_Surface* screen, StatusSign sign, int selected) {
	const Station* stations;
	const int count = OwnStations_all(&stations);
	const Station* station = selected >= 0 && selected < count ? &stations[selected] : NULL;
	RadioWords words;
	/* on the way to another station: nothing of the last one belongs under its name */
	const bool tuning = station && strcmp(station->url, Radio_url()) != 0;
	char stream[48], detail[256] = "";
	const char* text = "";
	Radio_words(&words);
	said = stream_words();
	describe_stream(stream, sizeof(stream), tuning);
	if (!tuning && said.state == FAILED) {
		text = T(Radio_error());
	} else if (!tuning && (said.title[0] || said.artist[0])) {
		text = said.title[0] ? said.title : said.artist;
		snprintf(detail, sizeof(detail), "%s", said.title[0] ? said.artist : "");
	} else if (station) {
		text = station->about[0] ? station->about : station->genre;
		snprintf(detail, sizeof(detail), "%s", station->about[0] ? station->genre : "");
	}
	const bool others = count > 1 && station;

	const PlayerPage page = {
		.id = station ? station->url : Radio_url(),
		.kind = "RADIO",
		.number = selected + 1,
		.count = count,
		.title = station && station->name[0] ? station->name : words.name[0] ? words.name
																			 : T("Radio"),
		.text = text,
		.detail = detail,
		.previous = others ? stations[(selected + count - 1) % count].name : NULL,
		.next = others ? stations[(selected + 1) % count].name : NULL,
		.on_the_way = tuning,
		.cover_name = station && station->name[0] ? station->name : NULL,
		.live = true,
		.stream = stream,
		.buffer = tuning || said.state == STOPPED || said.state == FAILED ? 0.0f : (float)said.buffer / 20.0f};
	PlayerUI_render(screen, sign, &page);
}

/* ------------------------------------------------------------- adding stations */

static RowList countries_view;

RowList* RadioUI_countryRows(void) {
	return &countries_view;
}

static void country_row(void* ctx, int i, bool selected, RowListRow* out) {
	const StationCountry* countries = ctx;
	(void)selected;
	out->label = countries[i].name;
}

void RadioUI_countries(SDL_Surface* screen, StatusSign sign) {
	const StationCountry* countries;
	const int count = WorldStations_countries(&countries);
	RowList* v = &countries_view;
	UIApp_beginPage(screen, "Add Stations", sign);
	v->title = NULL;
	v->font = font.medium;
	v->count = count;
	v->get_row = country_row;
	v->ctx = (void*)countries;
	v->list_id = countries;
	v->empty_title = "The list of countries could not be loaded";
	v->empty_subtitle = "Check the Wi-Fi and try again";
	v->empty_btn_pairs = (char*[]){"B", "BACK", "A", "TRY AGAIN", NULL};
	v->hint_pairs = (char*[]){"B", "BACK", "L1/R1", "LETTER", "A", "OPEN", NULL};
	UIApp_renderListView(v, screen);
}

typedef struct {
	const Station* stations;
	const int* order;
} CatalogRows;

static void catalog_row(void* ctx, int i, UIMediaRow* row) {
	static char about[256];
	const CatalogRows* rows = ctx;
	const Station* s = &rows->stations[rows->order[i]];
	join(about, sizeof(about), s->genre, s->about);
	set_station(row, s->name, about);
	row->chip = OwnStations_find(s->url) >= 0 ? "ADDED" : NULL;
}

static const char* country_name(const char* code) {
	const StationCountry* countries;
	for (int i = WorldStations_countries(&countries) - 1; code && i >= 0; i--)
		if (strcmp(countries[i].code, code) == 0)
			return countries[i].name;
	return N_("Stations");
}

void RadioUI_country(SDL_Surface* screen, StatusSign sign, const char* code, const int* order, int count, int selected, int* first) {
	CatalogRows rows = {.order = order};
	const int there = WorldStations_of(code, &rows.stations);
	UIApp_beginPage(screen, country_name(code), sign);
	if (there <= 0 || count <= 0) {
		UIKit_renderEmptyPage(screen, UI_GLYPH_RADIO, "No stations from here", "They change now and then: MENU has a refresh", (char*[]){"B", "BACK", NULL});
		return;
	}
	const bool added = OwnStations_find(rows.stations[order[selected]].url) >= 0;
	const UIMediaList list = {.id = code, .count = count, .selected = selected, .first = first, .row = catalog_row, .ctx = &rows, .hints = (char*[]){"B", "BACK", "A", added ? "REMOVE" : "ADD", NULL}};
	UIApp_renderMediaList(screen, &list);
}

void RadioUI_waiting(SDL_Surface* screen, StatusSign sign, bool for_stations) {
	UIApp_beginPage(screen, "Add Stations", sign);
	const int row_h = for_stations ? DP(DP_PILL) * 3 / 2 : TTF_FontHeight(font.medium) + DP(6);
	UIKit_renderSkeleton(screen, UIKit_contentTop(), screen->h - UIKit_hintStripHeight(), row_h, for_stations, for_stations);
	UIKit_renderHintStrip(screen, (char*[]){"B", "CANCEL", NULL});
}

void RadioUI_help(SDL_Surface* screen, StatusSign sign, int* first) {
	static const char* const lines[] = {
		"# " N_("With a computer"),
		N_("Open this file on the SD card, or make it:"),
		"  /.userdata/shared/helitone/radio/stations.txt",
		"",
		N_("Write one station a line:"),
		"  " N_("Name|URL|Genre|Slogan"),
		"",
		"# " N_("For example"),
		"  My Radio|http://example.com/live|Pop|All day",
		"",
		"- " N_("MP3, AAC and M3U8 streams play; 32 stations fit in."),
		"- " N_("The genre and the slogan may be left out."),
		"- " N_("fmstream.org has the addresses of many stations.")};
	UIApp_beginPage(screen, "Your own stations", sign);
	UIApp_renderTextPage(screen, lines, (int)(sizeof(lines) / sizeof(lines[0])), first, (char*[]){"B", "BACK", NULL});
}
