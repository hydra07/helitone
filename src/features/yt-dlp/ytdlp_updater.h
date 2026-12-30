#ifndef YTDLP_UPDATER_H
#define YTDLP_UPDATER_H

#include <stdbool.h>

typedef struct {
	bool running;
	bool complete;
	bool success;
	char version[32];
	char message[128];
} YtdlpUpdaterStatus;

void YtdlpUpdater_init(void);
/* Thread-local copy, valid until the next status read on this thread. */
const YtdlpUpdaterStatus* YtdlpUpdater_getStatus(void);
int YtdlpUpdater_start(void);
bool YtdlpUpdater_isRunning(void);
void YtdlpUpdater_setAudioOnly(bool audio_only);

#endif
