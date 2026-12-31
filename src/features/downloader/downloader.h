#ifndef DOWNLOADER_H
#define DOWNLOADER_H

#include <stdbool.h>
#include <stddef.h>

#include "platform/platform.h"

#define DOWNLOADER_MAX_QUEUE 100
#define DOWNLOADER_TITLE_LEN 256
#define DOWNLOADER_VIDEO_ID_LEN 32

typedef enum {
	DOWNLOADER_PENDING = 0,
	DOWNLOADER_DOWNLOADING,
	DOWNLOADER_FAILED
} DownloaderItemState;

typedef struct {
	char video_id[DOWNLOADER_VIDEO_ID_LEN];
	char title[DOWNLOADER_TITLE_LEN];
	DownloaderItemState state;
	int progress_percent;
} DownloaderItem;

int Downloader_init(void);
void Downloader_cleanup(void);

bool Downloader_canKeep(const char* id); /* one of SoundCloud also without yt-dlp */
int Downloader_queueAdd(const char* video_id, const char* title);
/* Also one that is being downloaded: that stops. False: it is not in the queue. */
bool Downloader_queueRemoveId(const char* video_id);
/* One that failed waits for its turn again; one that waits with nothing going on, because there
 * was no network, has it now. */
bool Downloader_queueRetry(const char* video_id);
bool Downloader_isRunning(void);
DownloaderItem* Downloader_getQueue(int* count);

/* The songs on the card, all of them in one folder. The file of one of them, false when it
 * is not there. */
#define DOWNLOADER_FOLDER CARD_PATH "/Music/Downloaded"
int Downloader_countOnCard(void);
bool Downloader_fileOf(const char* video_id, char* path, size_t size);

/* Pause owned yt-dlp work while the display is suspended. Pending queue items
 * resume after wake; cancellation remains scoped to the private YTDLP process
 * group created for the active item. */
void Downloader_setAudioOnly(bool audio_only);

#endif
