#ifndef CAPTIONS_H
#define CAPTIONS_H

#include <stdbool.h>

#include "nxnet/job.h"
#include "nxapi/youtube.h"

/* The words of a film that is played from the net: asked for beside the page, kept in memory. */
Job* Captions_ask(const char* video_id, const char* language); /* the language that is preferred: "vi" */
/* True once, when it has ended; the lyrics (services/lyrics.h) have the words then, if there are any. */
bool Captions_take(Job** job);
bool Captions_wait(const Job* job);
/* The best ones of a film as an SRT file, on the caller's thread */
bool Captions_save(const YtFilm* film, const char* language, const char* file, volatile bool* stop);

#endif
