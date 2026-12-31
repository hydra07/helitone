#ifndef CLOUD_H
#define CLOUD_H

#include <stdbool.h>
#include <stddef.h>

#include "nxnet/net_file.h"
#include "online.h"

/* What SoundCloud does for online.h: its songs, and the sound of those that YouTube does not give. From any thread; what asks waits for the net. */

void Cloud_init(void);

/* What goes with a song (by its path), or what is found by words */
void Cloud_ask(OnlineAnswer* answer, volatile bool* stop);

/* The last songs that were asked for are remembered by what they are called: their sound is asked for by an id alone. */
void Cloud_know(const char* path, int seconds); /* 0: how long it is nobody knows */
bool Cloud_pathOf(const char* id, char* path, size_t size);

void Cloud_lasts(const char* id, int seconds); /* it was found out by now, if it was not known */
int Cloud_secondsOf(const char* id);		   /* 0: it is not known */

/* YouTube has not given this one. True: it is worth looking for it here, which Cloud_sound does then. */
bool Cloud_missed(const char* id, NetFileFound why);
/* For NetFile_setRows. NET_FILE_SINGLE: it is YouTube's. */
NetFileFound Cloud_sound(const char* name, NetFileRow* row, volatile bool* should_stop);

#endif
