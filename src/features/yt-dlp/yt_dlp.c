#include "nxnet/file_sum.h"
#include "nxnet/net_save.h"
#include "nxnet/wifi_power.h"
#include "yt_dlp.h"

#include <errno.h>
#include <pthread.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "platform/platform.h"
#include "nxapi/yt_dlp.h"
#include "nxui/app/ui_language.h"

/* It does not come with the app: 40 MB, for the few songs that the app cannot save itself. Once somebody wants it, it is
 * fetched, and from then on it renews itself. */
#define YTDLP_PATH APP_DATA "/yt-dlp"
#define YTDLP_VERSION_PATH APP_DATA "/yt-dlp_version.txt"
/* This one, and none that anybody else hands out: it is a program, and nx-net takes the word of whoever answers. */
#define FIRST_VERSION "2026.12.12"
#define FIRST_URL "https://github.com/yt-dlp/yt-dlp/releases/download/" FIRST_VERSION "/yt-dlp_linux_aarch64"
#define FIRST_SHA256 "13bfe554bc33a4c476a57f95484ddc3003a67d57381002ce2193005b84cbb81a"
static bool initialized;
static pthread_mutex_t init_lock = PTHREAD_MUTEX_INITIALIZER;

static int64_t monotonic_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void stop_process_group(YTDLPProcess* process, bool timed_out) {
	if (!process || process->pid <= 0)
		return;
	if (timed_out)
		process->timed_out = true;
	else
		process->cancelled = true;
	kill(-process->pid, SIGTERM);
	for (int i = 0; i < 10; i++) {
		int status;
		pid_t result = waitpid(process->pid, &status, WNOHANG);
		if (result == process->pid) {
			process->active = false;
			return;
		}
		if (result < 0) {
			process->active = false;
			return;
		}
		usleep(100000);
	}
	kill(-process->pid, SIGKILL);
	for (int i = 0; i < 10; i++) {
		int status;
		pid_t result = waitpid(process->pid, &status, WNOHANG);
		if (result == process->pid || result < 0) {
			process->active = false;
			return;
		}
		usleep(50000);
	}
	int status;
	waitpid(process->pid, &status, 0);
	process->active = false;
}

static YTDLPResult result_for_status(YTDLPProcess* process, int status) {
	if (process->timed_out)
		return YTDLP_RESULT_TIMEOUT;
	if (process->cancelled)
		return YTDLP_RESULT_CANCELLED;
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
		return YTDLP_RESULT_OK;
	return YTDLP_RESULT_EXIT_FAILED;
}

static YTDLPResult start_process(YTDLPProcess* process, const char* command, bool capture_output) {
	if (!process || !command || !command[0] || !YTDLP_isAvailable())
		return YTDLP_RESULT_SPAWN_FAILED;
	memset(process, 0, sizeof(*process));
	process->output_fd = -1;
	int pipefd[2] = {-1, -1};
	if (capture_output && pipe(pipefd) != 0)
		return YTDLP_RESULT_SPAWN_FAILED;
	/* in the shell's place, not beside it: what ends the one ends the other */
	char line[2560];
	if (snprintf(line, sizeof(line), "exec %s", command) >= (int)sizeof(line))
		return YTDLP_RESULT_SPAWN_FAILED;
	const pid_t app = getpid(), pid = fork();
	if (pid < 0) {
		if (pipefd[0] >= 0)
			close(pipefd[0]);
		if (pipefd[1] >= 0)
			close(pipefd[1]);
		return YTDLP_RESULT_SPAWN_FAILED;
	}
	if (pid == 0) {
		setpgid(0, 0);
		/* The thread that started it waits for it. When that is gone the app was left, or has died: nobody wants
		 * what it would still fetch, and it would take the processor and the card from whatever comes next. */
		prctl(PR_SET_PDEATHSIG, SIGTERM);
		if (getppid() != app)
			_exit(127);
		if (capture_output) {
			close(pipefd[0]);
			dup2(pipefd[1], STDOUT_FILENO);
			close(pipefd[1]);
		}
		long max_fd = sysconf(_SC_OPEN_MAX);
		if (max_fd < 0 || max_fd > 1024)
			max_fd = 1024;
		for (int fd = 3; fd < (int)max_fd; fd++)
			close(fd);
		execl("/bin/sh", "sh", "-c", line, (char*)NULL);
		_exit(127);
	}
	setpgid(pid, pid);
	if (capture_output) {
		close(pipefd[1]);
		process->output_fd = pipefd[0];
	}
	process->pid = pid;
	process->started_ms = monotonic_ms();
	process->active = true;
	return YTDLP_RESULT_OK;
}

const char* YTDLP_resultMessage(YTDLPResult result) {
	switch (result) {
	case YTDLP_RESULT_OK:
		return N_("Complete");
	case YTDLP_RESULT_SPAWN_FAILED:
		return N_("yt-dlp is missing");
	case YTDLP_RESULT_TIMEOUT:
		return N_("YouTube took too long to answer");
	case YTDLP_RESULT_CANCELLED:
		return N_("Cancelled");
	case YTDLP_RESULT_EXIT_FAILED:
		break;
	}
	return N_("YouTube could not be reached");
}

static YTDLPResult run_to_end(const char* command, int timeout_sec, volatile bool* cancel) {
	YTDLPProcess process;
	YTDLPResult start = start_process(&process, command, false);
	if (start != YTDLP_RESULT_OK)
		return start;
	while (process.active) {
		int status;
		pid_t result = waitpid(process.pid, &status, WNOHANG);
		if (result == process.pid) {
			process.active = false;
			return result_for_status(&process, status);
		}
		if (result < 0) {
			process.active = false;
			return YTDLP_RESULT_EXIT_FAILED;
		}
		bool cancelled = cancel && __atomic_load_n(cancel, __ATOMIC_ACQUIRE);
		if (cancelled || (timeout_sec > 0 && YTDLP_processElapsedMs(&process) >= (int64_t)timeout_sec * 1000)) {
			stop_process_group(&process, !cancelled);
			return process.timed_out ? YTDLP_RESULT_TIMEOUT : YTDLP_RESULT_CANCELLED;
		}
		usleep(100000);
	}
	return YTDLP_RESULT_EXIT_FAILED;
}

/* It asks a dozen questions one after the other, and somebody waits: the Wi-Fi may not doze. */
YTDLPResult YTDLP_run(const char* command, int timeout_sec, volatile bool* cancel) {
	WifiPower_hurry(true);
	const YTDLPResult result = run_to_end(command, timeout_sec, cancel);
	WifiPower_hurry(false);
	return result;
}

YTDLPResult YTDLP_watchStart(YTDLPProcess* process, const char* command) {
	return start_process(process, command, true);
}

int64_t YTDLP_processElapsedMs(const YTDLPProcess* process) {
	return (!process || !process->started_ms) ? 0 : monotonic_ms() - process->started_ms;
}

void YTDLP_processCancel(YTDLPProcess* process) {
	stop_process_group(process, false);
}
void YTDLP_processTimeout(YTDLPProcess* process) {
	stop_process_group(process, true);
}

int YTDLP_watchReadLine(YTDLPProcess* process, char* line, size_t line_size, int wait_ms) {
	if (!process || process->output_fd < 0 || !line || line_size < 2)
		return -1;
	for (;;) {
		char* newline = memchr(process->output, '\n', process->output_len);
		if (newline) {
			size_t length = (size_t)(newline - process->output);
			if (length >= line_size)
				length = line_size - 1;
			memcpy(line, process->output, length);
			line[length] = '\0';
			size_t consumed = (size_t)(newline - process->output) + 1;
			memmove(process->output, process->output + consumed, process->output_len - consumed);
			process->output_len -= consumed;
			return 1;
		}
		struct pollfd pfd = {.fd = process->output_fd, .events = POLLIN | POLLHUP};
		int ready;
		do {
			ready = poll(&pfd, 1, wait_ms);
		} while (ready < 0 && errno == EINTR);
		if (ready == 0)
			return 0;
		if (ready < 0)
			return -1;
		char chunk[512];
		ssize_t bytes;
		do {
			bytes = read(process->output_fd, chunk, sizeof(chunk));
		} while (bytes < 0 && errno == EINTR);
		if (bytes <= 0) {
			close(process->output_fd);
			process->output_fd = -1;
			if (process->output_len) {
				size_t length = process->output_len < line_size - 1 ? process->output_len : line_size - 1;
				memcpy(line, process->output, length);
				line[length] = '\0';
				process->output_len = 0;
				return 1;
			}
			return -1;
		}
		size_t room = sizeof(process->output) - process->output_len;
		if ((size_t)bytes > room) {
			process->output_len = 0;
			room = sizeof(process->output);
		}
		memcpy(process->output + process->output_len, chunk, (size_t)bytes > room ? room : (size_t)bytes);
		process->output_len += (size_t)bytes > room ? room : (size_t)bytes;
	}
}

YTDLPResult YTDLP_watchFinish(YTDLPProcess* process) {
	if (!process || process->pid <= 0)
		return YTDLP_RESULT_SPAWN_FAILED;
	if (process->output_fd >= 0) {
		close(process->output_fd);
		process->output_fd = -1;
	}
	if (process->active) {
		int status;
		pid_t result = waitpid(process->pid, &status, 0);
		process->active = false;
		if (result != process->pid)
			return YTDLP_RESULT_EXIT_FAILED;
		return result_for_status(process, status);
	}
	return process->timed_out ? YTDLP_RESULT_TIMEOUT : process->cancelled ? YTDLP_RESULT_CANCELLED
																		  : YTDLP_RESULT_EXIT_FAILED;
}

/* Once: whoever looks whether it is there does not read the card for it. The commands look at the file again. */
bool YTDLP_init(void) {
	pthread_mutex_lock(&init_lock);
	if (!initialized) {
		mkdir(APP_DATA, 0755);
		YtDlp_setConfig(YTDLP_QUERY_CONFIG);
		initialized = true;
	}
	pthread_mutex_unlock(&init_lock);
	return access(YTDLP_PATH, X_OK) == 0;
}

bool YTDLP_isAvailable(void) {
	return YTDLP_init();
}

static bool is_the_one(const char* path) {
	char sum[65];
	return FileSum_sha256(path, sum) && strcmp(sum, FIRST_SHA256) == 0;
}

bool YTDLP_fetch(volatile int* percent, volatile bool* stop) {
	static const char fetched[] = YTDLP_PATH ".new";
	YTDLP_init();
	if (NetSave_file(FIRST_URL, fetched, percent, NULL, NULL, stop) <= 0)
		return false; /* what is there of it stays, for the next time */
	const bool fine = is_the_one(fetched) && chmod(fetched, 0755) == 0 && rename(fetched, YTDLP_PATH) == 0;
	if (fine)
		(void)YTDLP_writeVersion(FIRST_VERSION);
	else
		unlink(fetched);
	return fine;
}

int YTDLP_buildAudioDownload(char* cmd, size_t n, const char* video_id, const char* output_template, bool with_progress) {
	YTDLP_init();
	return YtDlp_audioCommand(cmd, n, YTDLP_PATH, video_id, output_template, with_progress);
}

int YTDLP_buildCaptions(char* cmd, size_t n, const char* video_id, const char* output_template) {
	YTDLP_init();
	return YtDlp_captionsCommand(cmd, n, YTDLP_PATH, video_id, output_template);
}

int YTDLP_buildSelfUpdate(char* cmd, size_t n) {
	snprintf(cmd, n, "%s -U >/tmp/helitone-yt-dlp.log 2>&1", YTDLP_PATH);
	return 0;
}

int YTDLP_readVersion(char* out, size_t n) {
	if (!out || !n)
		return -1;
	out[0] = '\0';
	char path[128], cmd[256];
	snprintf(path, sizeof(path), "/tmp/helitone-yt-dlp-version-%ld.txt", (long)getpid());
	snprintf(cmd, sizeof(cmd), "%s --version > '%s' 2>/dev/null", YTDLP_PATH, path);
	if (YTDLP_run(cmd, 15, NULL) != YTDLP_RESULT_OK) {
		unlink(path);
		return -1;
	}
	FILE* f = fopen(path, "r");
	if (!f)
		return -1;
	int ok = fgets(out, n, f) != NULL ? 0 : -1;
	char* nl = strchr(out, '\n');
	if (nl)
		*nl = '\0';
	fclose(f);
	unlink(path);
	return ok;
}

int YTDLP_writeVersion(const char* version) {
	FILE* f = fopen(YTDLP_VERSION_PATH, "w");
	if (!f)
		return -1;
	fprintf(f, "%s\n", version);
	fclose(f);
	return 0;
}

int YTDLP_readVersionManifest(char* out, size_t n) {
	if (!out || !n)
		return -1;
	out[0] = '\0';
	FILE* f = fopen(YTDLP_VERSION_PATH, "r");
	if (!f)
		return -1;
	int ok = fgets(out, n, f) != NULL ? 0 : -1;
	char* nl = strchr(out, '\n');
	if (nl)
		*nl = '\0';
	fclose(f);
	return ok;
}
