#include "sound_ring.h"

#include <stdlib.h>
#include <string.h>

#define FRAME (2 * sizeof(int16_t))

bool SoundRing_make(SoundRing* ring, unsigned size) {
	*ring = (SoundRing){.sound = malloc(size * FRAME), .size = size};
	return ring->sound != NULL;
}

void SoundRing_free(SoundRing* ring) {
	free(ring->sound);
	*ring = (SoundRing){0};
}

void SoundRing_empty(SoundRing* ring) {
	ring->put = ring->taken = ring->dropped = 0;
}

/* The first one that is still to be heard */
static unsigned first_of(const SoundRing* ring) {
	const unsigned taken = __atomic_load_n(&ring->taken, __ATOMIC_ACQUIRE), dropped = __atomic_load_n(&ring->dropped, __ATOMIC_ACQUIRE);
	return (int)(dropped - taken) > 0 ? dropped : taken;
}

unsigned SoundRing_level(const SoundRing* ring) {
	const unsigned first = first_of(ring);
	return __atomic_load_n(&ring->put, __ATOMIC_ACQUIRE) - first;
}

/* From `at` on, round its end */
static void copy(const SoundRing* ring, unsigned at, unsigned count, int16_t* out, const int16_t* in) {
	at &= ring->size - 1;
	const unsigned first = count < ring->size - at ? count : ring->size - at;
	if (in) {
		memcpy(ring->sound + at * 2, in, first * FRAME);
		memcpy(ring->sound, in + first * 2, (count - first) * FRAME);
	} else {
		memcpy(out, ring->sound + at * 2, first * FRAME);
		memcpy(out + first * 2, ring->sound, (count - first) * FRAME);
	}
}

unsigned SoundRing_put(SoundRing* ring, const int16_t* frames, unsigned count) {
	/* what was dropped is in its place until the other one has been there */
	const unsigned room = ring->size - (ring->put - __atomic_load_n(&ring->taken, __ATOMIC_ACQUIRE));
	count = count < room ? count : room;
	copy(ring, ring->put, count, NULL, frames);
	__atomic_store_n(&ring->put, ring->put + count, __ATOMIC_RELEASE);
	return count;
}

void SoundRing_drop(SoundRing* ring) {
	__atomic_store_n(&ring->dropped, ring->put, __ATOMIC_RELEASE);
}

unsigned SoundRing_take(SoundRing* ring, int16_t* frames, unsigned count) {
	const unsigned first = first_of(ring), there = __atomic_load_n(&ring->put, __ATOMIC_ACQUIRE) - first;
	count = count < there ? count : there;
	copy(ring, first, count, frames, NULL);
	__atomic_store_n(&ring->taken, first + count, __ATOMIC_RELEASE);
	return count;
}
