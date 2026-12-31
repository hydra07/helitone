#include "ui_utils.h"
#include "platform/platform.h"

#include <stdio.h>
#include <string.h>

#include "net_cover.h"
#include "music_icons.h"
#include "name_cover.h"
#include "online_song.h"
#include "thumbs.h"
#include "nxapi/youtube.h"
#include "radio.h"
#include "station_lists.h"
#include "nxav/cue_sheet.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_tokens.h"

// Get format name string
void format_day(char* out, size_t size, time_t day) {
	const time_t now = time(NULL);
	const int days = day < now ? (int)((now - day) / (24 * 3600)) : 0;
	out[0] = '\0';
	if (day <= 0)
		return;
	if (days < 2)
		snprintf(out, size, "%s", days == 0 ? T("Today") : T("Yesterday"));
	else if (days < 7)
		snprintf(out, size, T("%d days ago"), days);
	else if (days < 14)
		snprintf(out, size, "%s", T("Last week"));
	else if (days < 30)
		snprintf(out, size, T("%d weeks ago"), days / 7);
	else {
		struct tm then, today;
		localtime_r(&day, &then);
		localtime_r(&now, &today);
		strftime(out, size, then.tm_year == today.tm_year ? T("%b %d") : T("%b %d, %Y"), &then);
	}
}

void name_of_song(const char* path, char* out, size_t size) {
	char artist[2];
	if (!Covers_names(path, out, size, artist, sizeof(artist)) || !out[0])
		name_of_file(path, out, size);
}

void name_of_file(const char* path, char* out, size_t size) {
	char id[12];
	if (OnlineSong_is(path)) {
		OnlineSong_names(path, out, size, NULL, 0);
		return;
	}
	const char* name = strrchr(path, '/');
	snprintf(out, size, "%s", name ? name + 1 : path);
	char* cut = strrchr(out, '.');
	if (cut && cut != out)
		*cut = '\0';
	/* "03 Lanterns", "3. Lanterns", "12 - Lanterns", but not "99 Luftballons" */
	const size_t digits = strspn(out, "0123456789");
	const size_t between = strspn(out + digits, " .-_");
	if (digits > 0 && digits < 4 && between > 0 && out[digits + between] &&
		(out[0] == '0' || out[digits] != ' ' || (between > 1 && strspn(out + digits, " ") < between)))
		memmove(out, out + digits + between, strlen(out + digits + between) + 1);
	if (NetCover_filmOf(path, id) && (cut = strrchr(out, '[')) != NULL && cut != out) {
		while (cut > out && cut[-1] == ' ')
			cut--;
		*cut = '\0';
	}
}

const char* get_format_name(AudioFormat format) {
	switch (format) {
	case AUDIO_FORMAT_MP3:
		return "MP3";
	case AUDIO_FORMAT_FLAC:
		return "FLAC";
	case AUDIO_FORMAT_OGG:
		return "OGG";
	case AUDIO_FORMAT_WAV:
		return "WAV";
	case AUDIO_FORMAT_AIFF:
		return "AIFF";
	case AUDIO_FORMAT_MOD:
		return "MOD";
	case AUDIO_FORMAT_M4A:
		return "M4A";
	case AUDIO_FORMAT_ALAC:
		return "ALAC";
	case AUDIO_FORMAT_AAC:
		return "AAC";
	case AUDIO_FORMAT_OPUS:
		return "OPUS";
	case AUDIO_FORMAT_APE:
		return "APE";
	case AUDIO_FORMAT_DSD:
		return "DSD";
	default:
		return "---";
	}
}

/* An album, as a rule. Valid until the next call. */
static const char* folder_of(const char* path) {
	static char folder[PLAYBACK_URI_MAX];
	snprintf(folder, sizeof(folder), "%s", path);
	char* slash = strrchr(folder, '/');
	if (slash)
		*slash = '\0';
	return folder;
}

/* The letters of a folder would say little: it has the note that its songs have in lists. */
static SDL_Surface* album_cover(const char* folder, int side) {
	return NameCover_get(folder, Icon_get(ICON_SONG, false), side, UICoverPanel_radius());
}

SDL_Surface* folder_cover(const char* path, int side) {
	char room[1024];
	return NameCover_get(folder_of(CueSheet_onCard(path, room, sizeof(room))), Icon_get(ICON_SONG, false), side, UI_RADIUS_THUMB);
}

const CoverInfo* look_for_panel(SDL_Surface* screen, const char* path, bool song, UICoverPanel* panel) {
	const int side = UICoverPanel_side(screen);
	const CoverInfo* info = Covers_look(path, side, UICoverPanel_radius());
	panel->loading = info == NULL;
	if (info && info->image) {
		panel->cover = info->image;
		panel->cover_id = info->image_id;
	} else if (info) {
		const char* folder = song ? folder_of(path) : path;
		panel->cover = album_cover(folder, side);
		panel->cover_id = NameCover_id(folder);
	}
	return info;
}

TrackArtwork begin_track_artwork(SDL_Surface* screen, const PlaybackSnapshot* playback, int side) {
	TrackArtwork artwork = {0};
	/* what a podcast's or a video's own file has in it is not its artwork */
	const char* path = playback->artwork_key[0] == '/' ? playback->artwork_key : playback->uri;
	char id[ONLINE_SONG_ID], file[96], url[96];
	const bool online = OnlineSong_id(playback->uri, id);
	if (online) { /* in memory only, like the song */
		snprintf(file, sizeof(file), APP_TMP "/%s-cover.jpg", id);
		Yt_picture(id, true, url, sizeof(url));
		Thumbs_want(file, url);
		path = file;
	}
	if (path[0] == '/') {
		const CoverInfo* info = Covers_look(path, side, UICoverPanel_radius());
		if (!info)
			info = Covers_known(path, UICoverPanel_side(screen), UICoverPanel_radius());
		artwork.searching = info == NULL;
		if (info && info->image) {
			artwork.picture = info->image;
			snprintf(artwork.id, sizeof(artwork.id), "%016llx", (unsigned long long)info->image_id);
		}
		artwork.fetching = online && !artwork.picture && Thumbs_isComing(file);
		if (artwork.picture || artwork.searching || online)
			return artwork;
	}
	if (playback->source != PLAYBACK_SOURCE_LOCAL && playback->source != PLAYBACK_SOURCE_RADIO && playback->source != PLAYBACK_SOURCE_PHONE)
		return artwork; /* only songs are looked for by their names */
	artwork.fetching = NetCover_isLooking();
	/* the lock is held across the draw: a fetch may replace this picture */
	artwork.borrowed = true;
	artwork.picture = NetCover_hold();
	if (artwork.picture && artwork.picture->w > 0 && artwork.picture->h > 0) {
		UIArtworkKey key;
		UIArtworkKey_build(&key, NULL, NULL, NULL, artwork.picture);
		snprintf(artwork.id, sizeof(artwork.id), "%016llx", (unsigned long long)key.content_hash);
	} else {
		artwork.picture = NULL;
	}
	return artwork;
}

const char* track_cover_name(const PlaybackSnapshot* playback) {
	static char name[PLAYBACK_URI_MAX];
	const Station* stations;
	if (OnlineSong_is(playback->uri)) {
		snprintf(name, sizeof(name), "%s", playback->secondary_title);
		return name;
	}
	switch (playback->source) {
	case PLAYBACK_SOURCE_LOCAL:
		return folder_of(playback->uri);
	case PLAYBACK_SOURCE_RADIO: {
		const int count = OwnStations_all(&stations), i = OwnStations_find(Radio_url());
		snprintf(name, sizeof(name), "%s", i >= 0 && i < count ? stations[i].name : "");
		break;
	}
	default:
		snprintf(name, sizeof(name), "%s", playback->secondary_title);
		break;
	}
	return name;
}

void make_track_artwork(TrackArtwork* artwork, const PlaybackSnapshot* playback, const char* name, int side) {
	if (artwork->picture)
		return;
	end_track_artwork(artwork);
	if (!name)
		name = track_cover_name(playback);
	artwork->picture = playback->source == PLAYBACK_SOURCE_LOCAL ? album_cover(name, side) : NameCover_get(name, NULL, side, UICoverPanel_radius());
	if (artwork->picture)
		snprintf(artwork->id, sizeof(artwork->id), "%016llx", (unsigned long long)NameCover_id(name));
}

void end_track_artwork(TrackArtwork* artwork) {
	if (artwork->borrowed)
		NetCover_letGo();
	artwork->borrowed = false;
	artwork->picture = NULL;
}

void track_artwork_key(const TrackArtwork* artwork, UIArtworkKey* key) {
	UIArtworkKey_build(key, "track", "track", artwork->id, NULL);
}
