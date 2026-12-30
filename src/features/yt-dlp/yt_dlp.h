#ifndef YT_DLP_H
#define YT_DLP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
	YTDLP_RESULT_OK = 0,
	YTDLP_RESULT_SPAWN_FAILED,
	YTDLP_RESULT_TIMEOUT,
	YTDLP_RESULT_CANCELLED,
	YTDLP_RESULT_EXIT_FAILED,
} YTDLPResult;

// A child is always placed in its own process group.  This lets cancellation
// stop yt-dlp and any ffmpeg/post-processing child without touching another
// app process.
typedef struct {
	int pid;
	int output_fd;
	int64_t started_ms;
	bool active;
	bool cancelled;
	bool timed_out;
	char output[4096];
	size_t output_len;
} YTDLPProcess;

// What yt-dlp is told is in nxapi/yt_dlp.h, and can be changed on the card:
//   <the app's folder>/yt-dlp-queries.conf
#define YTDLP_QUERY_CONFIG APP_DATA "/yt-dlp-queries.conf"

bool YTDLP_init(void);
// After one-time initialization, availability checks do not parse query config.
bool YTDLP_isAvailable(void);
/* From its makers onto the card, and only if it is what they made. Waits; how much of it is there goes to *percent. */
bool YTDLP_fetch(volatile int* percent, volatile bool* stop);

// Execute a builder command with a bounded lifetime.  The command is run by a
// private shell solely because builders include safely quoted redirections.
YTDLPResult YTDLP_run(const char* command, int timeout_sec, volatile bool* cancel);
const char* YTDLP_resultMessage(YTDLPResult result);

// Streaming variant used only for download progress.  `readLine` returns 1
// for a line, 0 when no line was available within wait_ms, and -1 on EOF.
// Call YTDLP_watchFinish after EOF/cancel/timeout to reap the child.
YTDLPResult YTDLP_watchStart(YTDLPProcess* process, const char* command);
int YTDLP_watchReadLine(YTDLPProcess* process, char* line, size_t line_size, int wait_ms);
int64_t YTDLP_processElapsedMs(const YTDLPProcess* process);
void YTDLP_processCancel(YTDLPProcess* process);
void YTDLP_processTimeout(YTDLPProcess* process);
YTDLPResult YTDLP_watchFinish(YTDLPProcess* process);

// Commands for YTDLP_run and YTDLP_watchStart
int YTDLP_buildAudioDownload(char* cmd, size_t n, const char* video_id,
							 const char* output_template, bool with_progress);
int YTDLP_buildCaptions(char* cmd, size_t n, const char* video_id,
						const char* output_template);
int YTDLP_buildSelfUpdate(char* cmd, size_t n);
int YTDLP_readVersion(char* out, size_t n);
int YTDLP_writeVersion(const char* version);
int YTDLP_readVersionManifest(char* out, size_t n);

#endif
