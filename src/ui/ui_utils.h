#ifndef __UI_UTILS_H__
#define __UI_UTILS_H__

#include <stdbool.h>
#include <stdint.h>
#include <time.h>
#include "player.h"
#include "covers.h"
#include "playback/playback_types.h"
#include "nxui/app/ui_cover_panel.h"
#include "nxui/app/ui_effects.h"

/* When something came out: "Today", "3 days ago", "Oct 12", and with its year when that is not
 * this one. Empty for 0; a time to come (a feed without a zone, a wrong clock) is today. */
void format_day(char* out, size_t size, time_t day);

/* What to call the song at `path` where only its name is shown: its title, once its tags have
 * been read, else the file's name without what a download adds to it. */
void name_of_song(const char* path, char* out, size_t size);
void name_of_file(const char* path, char* out, size_t size); /* the latter, for any thread */

// Get format name string
const char* get_format_name(AudioFormat format);

/* What the cover service knows about `path`, put into a list page's panel. NULL
 * while it is still looking; the panel then keeps its last picture. Without a cover it
 * shows the one that is made of a song's folder, or of the folder or playlist itself. */
const CoverInfo* look_for_panel(SDL_Surface* screen, const char* path, bool song, UICoverPanel* panel);

/* The one that is made of a song's folder, for a small picture in a row; from a cache */
struct SDL_Surface* folder_cover(const char* path, int side);

/* The picture of what is playing. A song on the card has its own or its folder's, a podcast
 * or a video the file kept for it, `side` wide; until that has been made it may be the
 * smaller one of the list the song was opened from. Anything else has what was fetched for
 * it. */
typedef struct {
	SDL_Surface* picture; /* NULL without one; valid until end_track_artwork */
	char id[24];		  /* of the picture, not the track: "" without one */
	bool searching;		  /* the card has not answered yet */
	bool fetching;		  /* nor has the network */
	bool borrowed;
} TrackArtwork;

TrackArtwork begin_track_artwork(SDL_Surface* screen, const PlaybackSnapshot* playback, int side);
/* The name of its station, show or channel; for a song the folder, which is an album as a
 * rule. Valid until the next call. */
const char* track_cover_name(const PlaybackSnapshot* playback);
/* Without a picture: one made from that name (name_cover.h), or from `name` when the page
 * knows it better than what plays now; else NULL. */
void make_track_artwork(TrackArtwork* artwork, const PlaybackSnapshot* playback, const char* name, int side);
void end_track_artwork(TrackArtwork* artwork);
/* One key for every page, so they share the backdrop made from the picture. */
void track_artwork_key(const TrackArtwork* artwork, UIArtworkKey* key);

#endif
