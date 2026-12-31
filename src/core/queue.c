#include "queue.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "folder.h"

#define DEEPEST 10

void Queue_free(Queue* queue) {
	free(queue->songs);
	*queue = (Queue){0};
}

/* The songs have one place for as long as the queue is there: who plays one may hold on to it. */
static QueueSong* room_at(Queue* queue, int index) {
	if (!queue->songs)
		queue->songs = malloc(sizeof(QueueSong) * QUEUE_MOST);
	if (!queue->songs || queue->count == QUEUE_MOST)
		return NULL;
	QueueSong* song = &queue->songs[index];
	memmove(song + 1, song, sizeof(*song) * (size_t)(queue->count++ - index));
	return song;
}

static bool fill(QueueSong* song, const char* path, const char* name, AudioFormat format) {
	if (!song)
		return false;
	snprintf(song->path, sizeof(song->path), "%s", path);
	snprintf(song->name, sizeof(song->name), "%s", name);
	song->format = format;
	song->heard = false;
	return true;
}

bool Queue_add(Queue* queue, const char* path, const char* name, AudioFormat format) {
	return fill(room_at(queue, queue->count), path, name, format);
}

/* A song was put in at `index`, or taken out there (-1), or is only not to be drawn any more (0) */
static void move_drawn(Queue* queue, int index, int by) {
	int kept = 0;
	for (int i = 0; i < queue->drawn_count; i++) {
		const int one = queue->drawn[i];
		if (by > 0 || one != index)
			queue->drawn[kept++] = (short)(one >= index ? one + by : one); /* by 0 none of them moves */
	}
	queue->drawn_count = kept;
}

bool Queue_addNext(Queue* queue, const char* path, const char* name) {
	const int index = queue->count ? queue->at + 1 : 0;
	if (!fill(room_at(queue, index), path, name, AUDIO_FORMAT_UNKNOWN))
		return false;
	move_drawn(queue, index, 1);
	queue->drawn_count = queue->drawn_count < QUEUE_AHEAD ? queue->drawn_count : QUEUE_AHEAD - 1;
	memmove(&queue->drawn[1], &queue->drawn[0], sizeof(queue->drawn[0]) * (size_t)queue->drawn_count++);
	queue->drawn[0] = (short)index;
	return true;
}

bool Queue_remove(Queue* queue, int index) {
	if (index < 0 || index >= queue->count || index == queue->at)
		return false;
	queue->count--;
	memmove(&queue->songs[index], &queue->songs[index + 1], sizeof(QueueSong) * (size_t)(queue->count - index));
	queue->at -= index < queue->at;
	move_drawn(queue, index, -1);
	return true;
}

void Queue_cut(Queue* queue) {
	queue->count = queue->count ? queue->at + 1 : 0;
	queue->drawn_count = 0;
}

void Queue_forgetHeard(Queue* queue, int keep) {
	int heard = 0;
	for (int i = 0; i < queue->at; i++)
		heard += queue->songs[i].heard;
	for (int i = 0; heard > keep && i < queue->at;)
		if (queue->songs[i].heard && Queue_remove(queue, i))
			heard--;
		else
			i++; /* shuffle comes to it yet */
}

/* `song`: the one that has to be among them. When its folder has more than fit it begins with that one. */
static void add_folder(Queue* queue, const char* path, const char* song, int depth) {
	Folder folder;
	char below[512];
	if (depth > DEEPEST || !Folder_read(&folder, path, false))
		return;
	int first = folder.folders;
	if (song && folder.count - first > QUEUE_MOST)
		for (int i = first + QUEUE_MOST; i < folder.count; i++)
			if (snprintf(below, sizeof(below), "%s/%s", path, folder.entries[i].name) < (int)sizeof(below) && strcmp(below, song) == 0)
				first = i;
	for (int i = first; i < folder.count && queue->count < QUEUE_MOST; i++)
		if (snprintf(below, sizeof(below), "%s/%s", path, folder.entries[i].name) < (int)sizeof(below))
			(void)Queue_add(queue, below, folder.entries[i].name, folder.entries[i].format);
	for (int i = 0; i < folder.folders && queue->count < QUEUE_MOST; i++)
		if (snprintf(below, sizeof(below), "%s/%s", path, folder.entries[i].name) < (int)sizeof(below))
			add_folder(queue, below, NULL, depth + 1);
	Folder_free(&folder);
}

bool Queue_ofFolder(Queue* queue, const char* folder, const char* song) {
	Queue_free(queue);
	add_folder(queue, folder, song, 0);
	if (song)
		(void)Queue_goTo(queue, song);
	return queue->count > 0;
}

const QueueSong* Queue_song(const Queue* queue, int index) {
	return index >= 0 && index < queue->count ? &queue->songs[index] : NULL;
}

const QueueSong* Queue_now(const Queue* queue) {
	return Queue_song(queue, queue->at);
}

static bool is_drawn(const Queue* queue, int index) {
	for (int i = 0; i < queue->drawn_count; i++)
		if (queue->drawn[i] == index)
			return true;
	return false;
}

/* One more, out of those that were not heard in this round and are not drawn yet; when there are none a new round begins.
 * False: the few there are have all been drawn. */
static bool draw(Queue* queue) {
	if (queue->drawn_count == QUEUE_AHEAD)
		return false;
	queue->songs[queue->at].heard = true;
	for (int round = 0; round < 2; round++) {
		int left = 0;
		for (int i = 0; i < queue->count; i++)
			left += !queue->songs[i].heard && i != queue->at && !is_drawn(queue, i);
		if (!left) {
			for (int i = 0; i < queue->count; i++)
				queue->songs[i].heard = false;
			continue;
		}
		int which = rand() % left;
		for (int i = 0; i < queue->count; i++)
			if (!queue->songs[i].heard && i != queue->at && !is_drawn(queue, i) && which-- == 0) {
				queue->drawn[queue->drawn_count++] = (short)i;
				return true;
			}
	}
	return false;
}

int Queue_look(Queue* queue, int step, bool shuffle) {
	if (queue->count < 2)
		return -1;
	if (shuffle && step > 0) {
		if (is_drawn(queue, queue->at)) /* it was chosen by hand meanwhile */
			move_drawn(queue, queue->at, 0);
		while (queue->drawn_count < step && draw(queue))
			;
		return step <= queue->drawn_count ? queue->drawn[step - 1] : -1;
	}
	const int index = queue->at + step;
	return index >= 0 && index < queue->count ? index : -1;
}

int Queue_go(Queue* queue, int step, bool shuffle) {
	if (shuffle && step > 0 && queue->count == 1)
		return queue->at; /* the only one there is to draw */
	const int index = Queue_look(queue, step, shuffle);
	if (index >= 0) {
		if (shuffle && step > 0) { /* those up to it are used up */
			queue->drawn_count -= step;
			memmove(&queue->drawn[0], &queue->drawn[step], sizeof(queue->drawn[0]) * (size_t)queue->drawn_count);
		}
		queue->songs[queue->at].heard = true;
		queue->at = index;
	}
	return index;
}

bool Queue_goTo(Queue* queue, const char* path) {
	for (int i = 0; i < queue->count; i++)
		if (strcmp(queue->songs[i].path, path) == 0) {
			queue->at = i;
			return true;
		}
	return false;
}
