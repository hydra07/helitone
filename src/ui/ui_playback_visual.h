#ifndef UI_PLAYBACK_VISUAL_H
#define UI_PLAYBACK_VISUAL_H

#include <string.h>
#include "playback/playback_types.h"

/* Only semantic changes invalidate the software player surface. Position,
 * publication revision and clock ticks belong to retained dynamic layers. */
static inline bool UIPlayback_contentChanged(const PlaybackSnapshot* previous,
											 const PlaybackSnapshot* current) {
	if (!previous || !current)
		return previous != current;
	return previous->session_id != current->session_id ||
		   previous->source != current->source || previous->state != current->state ||
		   previous->duration_ms != current->duration_ms || previous->speed != current->speed ||
		   previous->source_format != current->source_format ||
		   previous->source_sample_rate != current->source_sample_rate ||
		   previous->output_sample_rate != current->output_sample_rate ||
		   previous->output_route != current->output_route ||
		   previous->source_bits_per_sample != current->source_bits_per_sample ||
		   previous->output_significant_bits != current->output_significant_bits ||
		   previous->source_pcm_format != current->source_pcm_format ||
		   previous->output_pcm_format != current->output_pcm_format ||
		   strcmp(previous->output_device_name, current->output_device_name) != 0 ||
		   previous->queue_index != current->queue_index || previous->queue_count != current->queue_count ||
		   previous->capabilities != current->capabilities ||
		   strcmp(previous->stable_id, current->stable_id) != 0 ||
		   strcmp(previous->uri, current->uri) != 0 ||
		   strcmp(previous->title, current->title) != 0 ||
		   strcmp(previous->secondary_title, current->secondary_title) != 0 ||
		   strcmp(previous->album, current->album) != 0 ||
		   strcmp(previous->artwork_key, current->artwork_key) != 0;
}

#endif
