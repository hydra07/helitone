#ifndef QUEUE_H
#define QUEUE_H

#include <stdbool.h>

#include "nxav/audio_format.h"

/* The songs that play one after the other, and which one it is. All 0 is an empty one. It does not lock anything. */
#define QUEUE_MOST 500 /* 780 bytes for each */

typedef struct {
	char path[512];
	char name[256];
	AudioFormat format; /* unknown: it is found out when it is opened */
} QueueSong;

typedef struct {
	QueueSong* songs;
	int count, at;
	int drawn; /* the one shuffle has drawn to be next, from 1; 0: none yet */
} Queue;

void Queue_free(Queue* queue);
/* At its end. False: it is full. */
bool Queue_add(Queue* queue, const char* path, const char* name, AudioFormat format);
/* Behind the one that plays, and shuffle comes to it as well */
bool Queue_addNext(Queue* queue, const char* path, const char* name);
bool Queue_remove(Queue* queue, int index); /* not the one that plays */
/* The songs of a folder and then of those in it, in place of what there is; it is at `song`, or at the first without
 * it. False: there is none. */
bool Queue_ofFolder(Queue* queue, const char* folder, const char* song);

const QueueSong* Queue_song(const Queue* queue, int index); /* NULL: there is none */
const QueueSong* Queue_now(const Queue* queue);
/* Where `step` songs on (or back) leads to, without going there; -1: nowhere. With shuffle, one is drawn for the next,
 * and it stays that one until Queue_go. */
int Queue_look(Queue* queue, int step, bool shuffle);
/* The same, and it is there now */
int Queue_go(Queue* queue, int step, bool shuffle);
bool Queue_goTo(Queue* queue, const char* path);

#endif
