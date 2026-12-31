#include "update.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include "platform/platform.h"
#include "nxnet/file_sum.h"
#include "nxnet/job.h"
#include "nxnet/net_save.h"
#include "nxnet/zip_file.h"
#include "nxui/app/ui_language.h"

#define REPOSITORY "hydra07/helitone"
#define FILE_NAME APP_NAME ".pak.zip"
#define FETCHED "/tmp/helitone-update.zip" /* memory, not the card */
#define KNOWN APP_DATA "/update.txt"	   /* when it was asked last, and what was there: "1798700000 0.9.2" */
/* Beside the app, as launch.sh knows them */
#define NEXT ".next"
#define BEFORE ".before"
#define REFUSED ".refused"

#define EVERY_S (24 * 60 * 60)
#define ASK_AFTER_MS 20000		  /* the start has enough to do */
#define RUNS_AFTER_MS 8000		  /* a version that has got so far does start */
#define SPARE ((uint64_t)8 << 20) /* stays free on the card */
#define PARTS_MOST 512

typedef struct {
	Release release;
	bool fine;
} Asked;

typedef struct {
	Release release;
	UpdateState end;
} Fetched;

static struct {
	UpdateState state;
	Release release;
	Job* job;
	volatile int percent;
	char known[24], refused[24];
	long long asked_at;
	uint32_t opened;
	bool tried;			  /* today's was asked for */
	bool new_here, again; /* it runs for the first time; it is to begin again */
} up;

// ------------------------------------------------------------------ files beside the app

static void remove_all(const char* path) {
	char inside[700];
	DIR* all = opendir(path);
	for (struct dirent* e; all && (e = readdir(all));)
		if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0 && snprintf(inside, sizeof(inside), "%s/%s", path, e->d_name) < (int)sizeof(inside))
			remove_all(inside);
	if (all)
		closedir(all);
	(void)remove(path);
}

static void read_word(const char* path, char* out, size_t size) {
	char* text = File_read(path, 64);
	snprintf(out, size, "%.*s", text ? (int)strcspn(text, "\r\n ") : 0, text ? text : "");
	free(text);
}

/* The path of a file in the zip, as it is beside the app: without the folder that all of it is in. NULL: there is none */
static const char* place_of(const char* name) {
	const char* slash = strchr(name, '/');
	return slash && slash[1] && slash[1] != '.' ? slash + 1 : NULL;
}

/* Whether it is there already, as it is in the zip */
static bool is_here(const char* place, const ZipEntry* e) {
	struct stat is;
	uint32_t crc;
	return stat(place, &is) == 0 && is.st_size == (off_t)e->size && ZipFile_crcOf(place, &crc) && crc == e->crc;
}

static bool write_text(const char* path, const char* text) {
	FILE* file = fopen(path, "w");
	bool fine = file && fputs(text, file) >= 0 && fflush(file) == 0 && fsync(fileno(file)) == 0;
	if (file)
		fine = fclose(file) == 0 && fine;
	return fine;
}

/* What is different of it goes into NEXT, and last of all the list of that: until the list is there, launch.sh takes nothing. */
static UpdateState unpack(ZipFile* zip, const char* version, volatile bool* stop) {
	static char list[PARTS_MOST * 64];
	bool different[PARTS_MOST] = {false}, has_start = false, has_app = false;
	const int count = ZipFile_count(zip);
	uint64_t bytes = 0;
	struct statvfs card;
	size_t used = 0;
	if (count > PARTS_MOST)
		return UPDATE_BROKEN;
	for (int i = 0; i < count && !*stop; i++) {
		const ZipEntry e = ZipFile_entry(zip, i);
		const char* place = e.folder ? NULL : place_of(e.name);
		has_start |= place && strcmp(place, "launch.sh") == 0;
		has_app |= place && strcmp(place, "helitone.elf") == 0;
		different[i] = place && !strpbrk(place, "\r\n") && !is_here(place, &e);
		bytes += different[i] ? e.size : 0;
	}
	if (!has_start || !has_app)
		return UPDATE_BROKEN;
	if (statvfs(".", &card) != 0 || (uint64_t)card.f_bavail * card.f_frsize < bytes + SPARE)
		return UPDATE_NO_ROOM;
	remove_all(NEXT);
	uint64_t done = 0;
	for (int i = 0; i < count && !*stop; i++) {
		char path[600];
		const ZipEntry e = ZipFile_entry(zip, i);
		if (!different[i])
			continue;
		snprintf(path, sizeof(path), NEXT "/%s", place_of(e.name));
		char* slash = strrchr(path, '/');
		*slash = '\0';
		Folder_make(path);
		*slash = '/';
		const int n = snprintf(list + used, sizeof(list) - used, "%s\n", place_of(e.name));
		if (n < 0 || used + (size_t)n >= sizeof(list) || !ZipFile_unpack(zip, i, path)) {
			remove_all(NEXT);
			return UPDATE_NO_ROOM;
		}
		(void)chmod(path, 0755); /* where the card's files have such a thing */
		used += (size_t)n;
		done += e.size;
		up.percent = 90 + (int)(done * 10 / (bytes ? bytes : 1));
	}
	if (*stop || !used) {
		remove_all(NEXT);
		return *stop ? UPDATE_THERE : UPDATE_NEWEST;
	}
	if (!write_text(NEXT "/version", version) || !write_text(NEXT "/files", list)) {
		remove_all(NEXT);
		return UPDATE_NO_ROOM;
	}
	sync();
	return UPDATE_READY;
}

// ------------------------------------------------------------------ on a thread of its own

static void ask(void* data, volatile bool* stop) {
	Asked* a = data;
	a->fine = Release_newest(REPOSITORY, FILE_NAME, &a->release, stop);
}

static volatile int fetched_percent;

static void fetch_one(Fetched* f, volatile bool* stop) {
	char sum[65];
	f->end = UPDATE_BROKEN;
	if (NetSave_file(f->release.url, FETCHED, &fetched_percent, NULL, NULL, stop) != f->release.size) {
		f->end = *stop ? UPDATE_THERE : UPDATE_BROKEN;
		return;
	}
	ZipFile* zip = FileSum_sha256(FETCHED, sum) && strcmp(sum, f->release.sum) == 0 ? ZipFile_open(FETCHED) : NULL;
	if (zip)
		f->end = unpack(zip, f->release.version, stop);
	ZipFile_close(zip);
	(void)remove(FETCHED);
}

/* One that was stopped may still be at its last piece when it is wanted again. */
static void fetch(void* data, volatile bool* stop) {
	static bool busy;
	while (__atomic_exchange_n(&busy, true, __ATOMIC_ACQUIRE)) {
		if (*stop)
			return;
		usleep(50000);
	}
	fetch_one(data, stop);
	__atomic_store_n(&busy, false, __ATOMIC_RELEASE);
}

// ------------------------------------------------------------------ the page's side

static void keep_known(void) {
	char text[64];
	snprintf(text, sizeof(text), "%lld %s\n", up.asked_at, up.known[0] ? up.known : "-");
	(void)File_write(KNOWN, text);
}

const char* Update_open(void) {
	static char said[96];
	char here[24], *kept = File_read(KNOWN, 64);
	memset(&up, 0, sizeof(up));
	up.opened = SDL_GetTicks();
	if (kept)
		(void)sscanf(kept, "%lld %23s", &up.asked_at, up.known);
	free(kept);
	if (!up.known[0] || Release_compare(up.known, APP_VERSION) <= 0)
		up.known[0] = '\0';
	read_word(BEFORE "/version", here, sizeof(here));
	read_word(REFUSED, up.refused, sizeof(up.refused));
	if (up.refused[0] && access(REFUSED ".said", F_OK) != 0) {
		(void)write_text(REFUSED ".said", "");
		snprintf(said, sizeof(said), T("%s did not start. The one before is back"), up.refused);
		return said;
	}
	up.new_here = access(BEFORE "/files", F_OK) == 0;
	if (!up.new_here || strcmp(here, APP_VERSION) != 0)
		return NULL;
	snprintf(said, sizeof(said), T("This is version %s now"), here);
	return said;
}

void Update_close(void) {
	Job_leave(&up.job);
}

static void take_asked(void) {
	Asked* a = Job_take(&up.job);
	up.state = a && a->fine ? UPDATE_NEWEST : UPDATE_NO_ANSWER;
	if (a && a->fine) {
		up.release = a->release;
		up.known[0] = '\0';
		if (Release_compare(a->release.version, APP_VERSION) > 0) {
			up.state = UPDATE_THERE;
			snprintf(up.known, sizeof(up.known), "%s", a->release.version);
		}
	}
	/* also without an answer: or it would ask again and again */
	up.asked_at = (long long)time(NULL);
	keep_known();
	free(a);
}

static void take_fetched(void) {
	Fetched* f = Job_take(&up.job);
	up.state = f ? f->end : UPDATE_BROKEN;
	free(f);
}

void Update_tick(void) {
	const uint32_t runs = SDL_GetTicks() - up.opened;
	if (up.job && Job_done(up.job))
		up.state == UPDATE_ASKS ? take_asked() : take_fetched();
	if (up.new_here && runs > RUNS_AFTER_MS) { /* the list goes first: without it nothing is taken back */
		up.new_here = false;
		(void)remove(BEFORE "/files");
		remove_all(BEFORE);
		(void)remove(REFUSED), (void)remove(REFUSED ".said");
	}
	if (up.tried || up.state != UPDATE_UNKNOWN || runs < ASK_AFTER_MS)
		return;
	const long long since = (long long)time(NULL) - up.asked_at;
	if (since >= 0 && since < EVERY_S) /* a clock that was set back counts as another day */
		up.tried = true;
	else if (State_now().online) {
		up.tried = true;
		Update_ask();
	}
}

UpdateState Update_state(void) {
	return up.state;
}

const Release* Update_release(void) {
	return &up.release;
}

int Update_percent(void) {
	return up.percent >= 90 ? up.percent : __atomic_load_n(&fetched_percent, __ATOMIC_RELAXED) * 9 / 10;
}

const char* Update_known(void) {
	return strcmp(up.known, up.refused) != 0 ? up.known : "";
}

void Update_ask(void) {
	if (up.job)
		return;
	up.job = Job_start(ask, calloc(1, sizeof(Asked)), free);
	up.state = up.job ? UPDATE_ASKS : UPDATE_NO_ANSWER;
}

void Update_fetch(void) {
	Fetched* f = up.job ? NULL : calloc(1, sizeof(*f));
	if (!f)
		return;
	f->release = up.release;
	up.percent = 0;
	__atomic_store_n(&fetched_percent, 0, __ATOMIC_RELAXED);
	up.job = Job_start(fetch, f, free);
	up.state = up.job ? UPDATE_COMES : UPDATE_BROKEN;
}

void Update_stop(void) {
	if (!up.job)
		return;
	const bool asked = up.state == UPDATE_ASKS;
	Job_leave(&up.job);
	up.state = asked ? UPDATE_UNKNOWN : UPDATE_THERE;
}

void Update_startAgain(void) {
	up.again = true;
}

bool Update_startsAgain(void) {
	return up.again;
}
