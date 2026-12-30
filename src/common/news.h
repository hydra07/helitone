#ifndef __NEWS_H__
#define __NEWS_H__

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What became of something that went on in the background: a song has come, another could not be
 * had. Any thread tells it; a line says so over whatever page is open (page.c), and when
 * the screen is off, as soon as it is on again. */

/* `what` is a text for T() with one %s in it, for the name; it has to last. */
void News_tell(const char* what, const char* name);
/* Something for `folder` that could not be downloaded, and why, when that can be seen from here. */
void News_notDownloaded(const char* name, const char* folder);
/* UI thread: the next line, when the one before has been there long enough. */
bool News_take(uint32_t now, char* line, size_t size);

#endif
