#ifndef FEED_DOWNLOADS_H
#define FEED_DOWNLOADS_H

#include <stdbool.h>

/* Episodes of podcasts on their way to the card, one after the other, on a thread of its own. Those that failed stay to
 * be tried again; all of them are there again when the app is opened the next time. */
#define FEED_DOWNLOADS_MOST 50

typedef struct {
	char feed[512]; /* the podcast's address */
	char show_title[256];
	char id[128], title[256];
	char url[512];
	int state; /* FeedDownloadState */
} FeedDownload;
typedef enum { FEED_DOWNLOAD_NONE = -1,
			   FEED_DOWNLOAD_WAITS,
			   FEED_DOWNLOAD_COMES,
			   FEED_DOWNLOAD_FAILED = 3 } FeedDownloadState; /* as they stand in the file */

void FeedDownloads_open(void); /* nothing begins by itself */
void FeedDownloads_close(void);
/* In the dark they rest, and go on afterwards. */
void FeedDownloads_setDark(bool dark);

/* One more, or one that has failed, or one that still waits from an earlier time: they begin. False: there is no room. */
bool FeedDownloads_add(const FeedDownload* episode);
void FeedDownloads_cancel(const char* feed, const char* id);
void FeedDownloads_cancelAll(const char* feed);

FeedDownloadState FeedDownloads_state(const char* feed, const char* id, int* percent);
int FeedDownloads_all(FeedDownload* episodes, int most);
/* Another number whenever one of these would say something else */
unsigned FeedDownloads_stamp(void);

#endif
