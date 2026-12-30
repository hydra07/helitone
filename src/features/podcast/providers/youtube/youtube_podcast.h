#ifndef __YTPODCAST_H__
#define __YTPODCAST_H__

#include <stdbool.h>
#include <stdint.h>

#include "nxnet/job.h"

// Channels of YouTube to follow, and their films to listen to. For the UI's thread, unless it says
// otherwise; what goes on beside it is taken in by YTP_update.

#define YTP_MAX_SUBS 50
#define YTP_MAX_EPISODES 100
#define YTP_MAX_RESULTS 20
#define YTP_MAX_TITLE 256
#define YTP_MAX_URL 512
#define YTP_ID_LEN 64
#define YTP_MAX_CONTINUE 10
#define YTP_MAX_WAITING 50
#define YTP_DATA_DIR APP_DATA "/ytpodcast"

typedef struct {
	char channel_id[YTP_ID_LEN]; // UC...
	char title[YTP_MAX_TITLE];
	int episode_count;				 // as of the last refresh
	char thumb_video_id[YTP_ID_LEN]; // its latest film, for a picture when it has none of its own
	char avatar_url[YTP_MAX_URL];
} YTPChannel;

typedef struct {
	char channel_id[YTP_ID_LEN];
	char title[YTP_MAX_TITLE];
	char avatar_url[YTP_MAX_URL];
} YTPSearchResult;

typedef struct {
	bool answered; // false: nobody did
	int count;
	YTPSearchResult channels[YTP_MAX_RESULTS];
} YTPFound;

typedef struct {
	char video_id[YTP_ID_LEN];
	char channel_id[YTP_ID_LEN];
	char episode_title[YTP_MAX_TITLE];
	char channel_title[YTP_MAX_TITLE];
} YTPContinueEntry;

typedef struct {
	char video_id[YTP_ID_LEN];
	char title[YTP_MAX_TITLE];
	int duration_sec;
	char upload_date[12]; // YYYYMMDD, "" when it is not known
	int64_t published;	  // the same to the second, for the latest ones; else 0
	bool downloaded;
	int progress_sec; // -1: heard to its end
} YTPEpisode;

typedef enum {
	YTP_TASK_IDLE = 0,
	YTP_TASK_RUNNING,
	YTP_TASK_DONE,
	YTP_TASK_ERROR,
	YTP_TASK_PAUSED
} YTPTaskState;

typedef struct {
	YTPTaskState state;
	int progress_percent;
	char message[256];
	char current_title[YTP_MAX_TITLE];
} YTPStatus;

int YTP_init(void);
void YTP_cleanup(void);
void YTP_update(void);		// every pass: downloads go on, what has ended is taken in
bool YTP_pollChanged(void); // true once: something is another now
/* Downloads rest while the screen is off, and go on after it. */
void YTP_setAudioOnly(bool audio_only);

// ---- channels ----
int YTP_getSubscriptionCount(void);
YTPChannel* YTP_getSubscription(int index);
int YTP_findSubscription(const char* channel_id); // -1: it is not followed
bool YTP_isSubscribed(const char* channel_id);
int YTP_subscribe(const char* channel_id, const char* title, const char* avatar_url); // its index
int YTP_unsubscribe(int index);														  // with its files

// ---- asking YouTube ----
Job* YTP_find(const char* words);
bool YTP_takeFound(Job** job, YTPFound* found); // false: not yet
typedef enum { YTP_REFRESH_RUNS,
			   YTP_REFRESHED,
			   YTP_REFRESH_FAILED } YTPRefreshed;
Job* YTP_refresh(const char* channel_id); // its films, into its file
YTPRefreshed YTP_takeRefreshed(Job** job);
int64_t YTP_refreshedAt(const char* channel_id); // when that changed the file; 0: never

// ---- films ----
/* Out of its file, the latest first; how many. Any thread. */
int YTP_readEpisodes(const char* channel_id, YTPEpisode* out, int most);
bool YTP_episodeDownloaded(const char* channel_id, const char* video_id, char* path_out, int path_size); // any thread
void YTP_saveProgress(const char* video_id, int position_sec);											 // any thread
int YTP_getProgress(const char* video_id);																 // any thread

// ---- files ----
typedef struct {
	char channel_id[YTP_ID_LEN], video_id[YTP_ID_LEN], title[YTP_MAX_TITLE];
	bool failed, loading;
	int percent;
} YTPWaiting;
/* One after the other, for as long as the app is open. Also one that failed, once more. */
bool YTP_queueDownload(const char* channel_id, const char* video_id, const char* title);
void YTP_cancelDownload(const char* video_id);
int YTP_waitingCount(void);
bool YTP_getWaiting(int index, YTPWaiting* out);
bool YTP_getComing(const char* video_id, YTPWaiting* out); // false: it is not in the line
bool YTP_isDownloading(void);
bool YTP_deleteDownload(const char* channel_id, const char* video_id);

void YTP_episodeThumbUrl(const char* video_id, char* buf, int buf_size);
void YTP_thumbCachePath(const char* video_id, char* buf, int buf_size);
void YTP_channelAvatarPath(const char* channel_id, char* buf, int buf_size);
bool YTP_subtitlePath(const char* channel_id, const char* video_id, char* buf, int buf_size); // true: it is there

/* What was begun in versions that kept such a list for channels alone */
const YTPContinueEntry* YTP_getContinue(int index);

#endif // __YTPODCAST_H__
