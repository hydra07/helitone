#ifndef RESUME_H
#define RESUME_H

#include <stdbool.h>

#include "platform/platform.h"

/* Where the last song was, to go on with it another day. The place is in a file of this app's own. When the system's own
 * player goes on with the song (core/background.h) the place goes with it: the file is gone then. From any thread. */

typedef enum { RESUME_NOTHING,
			   RESUME_FOLDER,
			   RESUME_PLAYLIST } ResumeKind; /* the numbers are the files' */

typedef struct {
	ResumeKind kind;
	char folder[512], playlist[512]; /* what the queue was made of: the one that `kind` says */
	char path[512], name[256];		 /* the song, and what it is called */
	int index;						 /* which one of the queue */
	int position_ms;
} ResumePlace;

void Resume_open(const ResumePlace* given_back); /* where it is if it was given away; may be all 0 */

bool Resume_place(ResumePlace* place); /* false: there is none */
void Resume_keep(const ResumePlace* place);
void Resume_moved(int position_ms); /* the same song, later on */
void Resume_forget(void);			/* the queue has come to its end */

/* The other player has the place now. */
void Resume_giveAway(void);
bool Resume_isGivenAway(void);

#endif
