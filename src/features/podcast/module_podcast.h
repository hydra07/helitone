#ifndef MODULE_PODCAST_H
#define MODULE_PODCAST_H

#include <SDL2/SDL.h>
#include <stdbool.h>

#include "page.h"
#include "playback/playback_types.h"

// Podcasts and channels of YouTube, as one section: what is followed, what is new, what is on the
// card, and the player for them. `playing`: opened by the card of what plays, on its player page,
// and back from there leaves the section.
PageEnd PodcastModule_run(SDL_Surface* screen, bool playing);

/* For the playback service (its thread) and whoever takes the sound over */
bool PodcastModule_isActive(void);
void PodcastModule_controlTick(bool natural_completion);
void PodcastModule_controlCommand(const PlaybackCommand* command);
void PodcastModule_stopForSourceSwitch(void);

#endif
