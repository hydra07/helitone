#ifndef GOES_WITH_H
#define GOES_WITH_H

#include <stdbool.h>

#include "queue.h"

/* What goes on after a song from the net: which songs those are is chosen by what the listener does with them (nxapi/next_songs.h). All
 * of it stays on this device, in a file of 300 lines at most, and goes with the list of what was played when that is cleared. */

#define GOES_WITH_MOST 12 /* at a time: with what is left some 50 minutes, as much as is fetched in the dark (core/ahead.h) */

/* Another evening begins with this one: its path, or the name of one from the card */
void GoesWith_begin(const char* song);
/* It is over, or was left: so much of it was heard, 0 to 1 */
void GoesWith_left(const char* path, float part);
void GoesWith_kept(const char* id);
/* The next ones. Asks beside whoever calls, who comes again. 0: nothing yet; -1: nobody knows any. `before`: the queue, up to its
 * end; `last`: its last song, or what one from the card is called. */
int GoesWith_more(const char* last, const QueueSong* before, int before_count, QueueSong* songs, int most);

void GoesWith_keep(void); /* onto the card, if something is new */
void GoesWith_forget(void);
void GoesWith_quit(void);

#endif
