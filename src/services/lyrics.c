#include "lyrics.h"
#include "lyrics_near.h"

#include <pthread.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "platform/platform.h"
#include "folder.h"
#include "page.h"
#include "net_cover.h"
#include "nxapi/lrc.h"
#include "nxapi/lyrics_db.h"
#include "nxapi/song_name.h"
#include "nxav/media_tags.h"
#include "online_song.h"
#include "playback/playback_service.h"

#define LINES_MOST 1024
#define TEXT_MOST (256 << 10)
#define CAPTIONS_MOST (1 << 20)
#define ASK_AGAIN_S (7 * 24 * 3600)				 /* after the database had nothing */
#define ASKED_FOR_WORDS "[re:asked for words]\n" /* a kept text: times for words were asked for as well */
#define WORDS_AGAIN_S (30 * 24 * 3600)			 /* somebody may have written them meanwhile */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; /* for all of this */
static struct {
	char path[512], artist[256], title[256]; /* whose words they are, or are to be */
	LyricLine* lines;
	int count;
	LyricsState state;
	uint64_t version;
	int asked; /* so many times; a thread that was asked before that comes too late */
} now;

/* What a thread is to find, in a copy of its own */
typedef struct {
	char path[512], artist[256], title[256];
	int duration_sec;
	int asked;
	bool ahead;		/* only to know when is sung, in a song that may never be shown */
	uint32_t light; /* it has not been dark since */
} Search;

typedef struct {
	LyricLine* lines; /* room for LINES_MOST */
	int count;
	LyricsState state;
	int worth;
} Found;

static bool is_light(void) {
	PlaybackService* service = PlaybackService_global();
	return !Dark_is() && !(service && PlaybackService_isAudioOnly(service));
}

static bool still_wanted(const Search* s) {
	return is_light() && Dark_notSince(s->light) && (s->ahead || __atomic_load_n(&now.asked, __ATOMIC_ACQUIRE) == s->asked);
}

// ------------------------------------------------------------------ where they are from

static void kept_file(const Search* s, char* path, size_t size) {
	char both[520];
	snprintf(both, sizeof(both), "%s - %s", s->artist, s->title);
	snprintf(path, size, LYRICS_FOLDER "/%08x.lrc", Small_hash(both));
}

/* An empty one says that there are none. */
static void keep(const char* path, const char* text) {
	const bool marked = text[0] && strcmp(text, LRC_INSTRUMENTAL) != 0;
	const size_t size = strlen(text) + sizeof(ASKED_FOR_WORDS);
	char* all = malloc(size);
	if (!all)
		return;
	snprintf(all, size, "%s%s", marked ? ASKED_FOR_WORDS : "", text);
	Folder_make(LYRICS_FOLDER);
	(void)File_write(path, all);
	free(all);
}

/* True when the text says something: lines, or that there is nothing to sing. */
static bool use_text(const Search* s, const char* text, bool trust_times, Found* found) {
	found->count = found->worth = 0;
	found->state = LYRICS_NONE;
	if (!text)
		return false;
	if (!strncmp(text, LRC_INSTRUMENTAL, strlen(LRC_INSTRUMENTAL))) {
		found->state = LYRICS_INSTRUMENTAL;
		found->worth = 1;
		return true;
	}
	bool timed = false;
	found->count = Lrc_parse(text, found->lines, LINES_MOST, s->duration_sec * 1000, &timed);
	found->state = !found->count ? LYRICS_NONE : timed && trust_times ? LYRICS_TIMED
																	  : LYRICS_PLAIN;
	found->worth = Lrc_worth(found->lines, found->count, found->state == LYRICS_TIMED, s->duration_sec * 1000);
	return found->count > 0;
}

/*
 * Which words are seen. All that is on the card is looked at, and the one that is worth most wins (Lrc_worth): word by word
 * before line by line before no times at all. Of two that are worth the same the nearer one: a file called like the song,
 * one called like its title, what is in the song's own file, what was kept from the database.
 *
 * What somebody has put on the card is never taken away for something else: from the database only the same words with better
 * times may take its place (is_same), and then with the meanings of the one it replaces.
 */
#define NEAR_FILE 30 /* added to its worth */
#define NEAR_NAME 20
#define NEAR_TAGS 10
#define SAME_SONG 60 /* of a hundred lines */

/* Into `best` if it is better; the two change places, for each has room of its own. */
static bool offer(Found* best, Found* other, int nearness) {
	if (!other->worth || other->worth + nearness <= best->worth)
		return false;
	const Found was = *best;
	*best = *other;
	best->worth += nearness;
	*other = was;
	return true;
}

static bool is_same(const Found* one, const Found* other) {
	return Lrc_alike(one->lines, one->count, other->lines, other->count, one->state == LYRICS_TIMED && other->state == LYRICS_TIMED) >= SAME_SONG;
}

/* song.lrc beside song.mp3, or whatever it is called there; and what the song's file has in it */
static void from_card(const Search* s, Found* best, Found* other) {
	LyricsNear files[LYRICS_NEAR_MOST];
	MediaTags tags;
	if (!s->path[0])
		return;
	const int count = LyricsNear_find(s->path, s->artist, s->title, files, LYRICS_NEAR_MOST);
	for (int i = 0; i < count; i++) {
		char* text = File_read(files[i].path, TEXT_MOST);
		if (use_text(s, text, true, other))
			(void)offer(best, other, files[i].fits == 100 ? NEAR_FILE : NEAR_NAME);
		free(text);
	}
	if (MediaTags_read(s->path, MEDIA_TAGS_LYRICS, &tags) && use_text(s, tags.lyrics, true, other))
		(void)offer(best, other, NEAR_TAGS);
	MediaTags_free(&tags);
}

/* `known` comes back true when the database was asked lately, whatever it had; `by_line` when this has
 * times for lines only, and there may be better by now. */
static bool from_cache(const Search* s, const char* cache_path, bool* known, bool* by_line, Found* found) {
	struct stat st;
	*known = *by_line = false;
	if (stat(cache_path, &st) != 0)
		return false;
	if (st.st_size == 0) {
		const time_t now = time(NULL);
		*known = st.st_mtime <= now && now - st.st_mtime < ASK_AGAIN_S;
		return false;
	}
	char* text = File_read(cache_path, TEXT_MOST);
	const bool ok = use_text(s, text, true, found);
	const time_t age = time(NULL) - st.st_mtime;
	*by_line = ok && found->state != LYRICS_INSTRUMENTAL && !Lrc_hasWords(found->lines, found->count) &&
			   (strncmp(text, ASKED_FOR_WORDS, strlen(ASKED_FOR_WORDS)) != 0 || age > WORDS_AGAIN_S);
	*known = ok && !*by_line;
	free(text);
	return ok;
}

static bool wanted_still(const void* search) {
	return still_wanted(search);
}

/* `better`: there are times for the lines already, and nothing without them may take their place. */
static bool from_database(const Search* s, const char* cache_path, bool better, Found* found) {
	const LyricsAnswer answer = LyricsDb_ask(&(LyricsQuestion){.artist = s->artist, .title = s->title, .duration_sec = s->duration_sec, .should_stop = Dark_flag(), .wanted = wanted_still, .who = s});
	const bool ok = still_wanted(s) && use_text(s, answer.text, answer.exact, found);
	if (ok && answer.exact && (!better || found->state == LYRICS_TIMED))
		keep(cache_path, answer.text);
	else if (!ok && answer.nothing && still_wanted(s))
		keep(cache_path, "");
	free(answer.text);
	return ok;
}

// ------------------------------------------------------------------ when somebody sings

/* The song that is heard, the next one, and one that was to be the next. */
#define SINGING_KEPT 3
static struct {
	char path[512];
	SungSpan* spans;
	int count;
} singing[SINGING_KEPT]; /* under the lock */
static int singing_next;

static int spans_of(const Found* found, SungSpan* spans) {
	int count = 0;
	for (int i = 0; found->state == LYRICS_TIMED && i < found->count; i++) {
		const LyricLine* line = &found->lines[i];
		const int length = Lrc_sungFor(line);
		if (length > 0)
			spans[count++] = (SungSpan){(float)line->start_ms / 1000.0f, (float)(line->start_ms + length) / 1000.0f};
	}
	return count;
}

static int singing_of(const char* path) {
	for (int i = 0; i < SINGING_KEPT; i++)
		if (path[0] && strcmp(singing[i].path, path) == 0)
			return i;
	return -1;
}

static void remember_singing(const char* path, const Found* found) {
	int i = singing_of(path);
	if (!path[0])
		return;
	if (i < 0) {
		i = singing_next;
		singing_next = (singing_next + 1) % SINGING_KEPT;
		snprintf(singing[i].path, sizeof(singing[i].path), "%s", path);
	}
	free(singing[i].spans);
	singing[i].spans = found && found->count > 0 ? malloc(sizeof(SungSpan) * (size_t)found->count) : NULL;
	singing[i].count = singing[i].spans ? spans_of(found, singing[i].spans) : 0;
}

int Lyrics_sung(const char* path, double from, double to, SungSpan* spans, int most) {
	int count = 0;
	pthread_mutex_lock(&lock);
	const int i = singing_of(path);
	for (int k = 0; i >= 0 && k < singing[i].count && count < most; k++) {
		const SungSpan s = singing[i].spans[k];
		if (s.to > from && s.from < to)
			spans[count++] = (SungSpan){(float)(s.from - from), (float)(s.to - from)};
	}
	pthread_mutex_unlock(&lock);
	return count;
}

// ------------------------------------------------------------------ the threads

/* In place of what there is, unless something else was asked for meanwhile */
static void publish(const Search* s, const Found* found) {
	pthread_mutex_lock(&lock);
	if (found->state != LYRICS_NONE) /* else it may only have got dark: what is known of it stays */
		remember_singing(s->path, found);
	if (still_wanted(s)) {
		LyricLine* lines = found->count > 0 ? malloc(sizeof(*lines) * (size_t)found->count) : NULL;
		if (lines)
			memcpy(lines, found->lines, sizeof(*lines) * (size_t)found->count);
		free(now.lines);
		now.lines = lines;
		now.count = lines ? found->count : 0;
		now.state = lines || !found->count ? found->state : LYRICS_NONE;
		now.version++;
	}
	pthread_mutex_unlock(&lock);
}

/* What a song is called, as the player says it: by that it is found again. */
static void name_it(Search* s) {
	MediaTags tags;
	char id[12];
	if (OnlineSong_is(s->path)) {
		OnlineSong_forLyrics(s->path, s->title, sizeof(s->title), s->artist, sizeof(s->artist));
		return;
	}
	if (MediaTags_read(s->path, MEDIA_TAGS_NAMES, &tags)) {
		snprintf(s->title, sizeof(s->title), "%s", tags.title);
		snprintf(s->artist, sizeof(s->artist), "%s", tags.artist);
	}
	MediaTags_free(&tags);
	if (!s->title[0])
		Folder_title(Folder_nameOf(s->path), s->title, sizeof(s->title));
	if (NetCover_filmOf(s->path, id))
		SongName_trim(s->title);
}

/* What the database has, now or kept from the last time, beside what was found on the card: `best` is that, or nothing. */
static bool take_theirs(Found* best, Found* theirs, bool from_the_card) {
	if (!from_the_card)
		return offer(best, theirs, 0);
	if (theirs->state != LYRICS_TIMED || theirs->worth <= best->worth || !is_same(best, theirs))
		return false;
	Lrc_lendMeanings(theirs->lines, theirs->count, best->lines, best->count);
	best->worth = 0;
	return offer(best, theirs, 0);
}

static void tell(const Search* s, const Found* best) {
	if (!s->ahead) {
		publish(s, best);
	} else if (best->worth) {
		pthread_mutex_lock(&lock);
		remember_singing(s->path, best);
		pthread_mutex_unlock(&lock);
	}
}

static void* run(void* data) {
	Search* s = data;
	char kept[200];
	bool asked_lately = false, by_line = false;
	Found best = {.lines = malloc(sizeof(LyricLine) * LINES_MOST)}, other = {.lines = malloc(sizeof(LyricLine) * LINES_MOST)};
	Thread_inBackground();
	if (best.lines && other.lines && (s->ahead || still_wanted(s))) {
		if (s->ahead)
			name_it(s);
		kept_file(s, kept, sizeof(kept));
		if (!OnlineSong_is(s->path))
			from_card(s, &best, &other);
		const bool from_the_card = best.worth > 0;
		if (from_cache(s, kept, &asked_lately, &by_line, &other))
			(void)take_theirs(&best, &other, from_the_card);
		/* What there is is seen at once; when the database knows better, it changes to that. */
		if (best.worth)
			tell(s, &best);
		const bool enough = best.state == LYRICS_INSTRUMENTAL || Lrc_hasWords(best.lines, best.count) || asked_lately;
		const bool may_ask = !enough && still_wanted(s) && !(s->ahead && (s->duration_sec < 1 || best.worth));
		const bool better = may_ask && from_database(s, kept, by_line, &other) && take_theirs(&best, &other, from_the_card);
		if (better || !best.worth)
			tell(s, &best);
	}
	free(best.lines);
	free(other.lines);
	free(s);
	return NULL;
}

static bool begin(const Search* what) {
	pthread_t thread;
	Search* s = malloc(sizeof(*s));
	if (!s)
		return false;
	*s = *what;
	if (pthread_create(&thread, NULL, run, s) != 0) {
		free(s);
		return false;
	}
	pthread_detach(thread);
	return true;
}

// ------------------------------------------------------------------ asking for them

/* Under the lock: nothing is known yet about this one, and whoever still looks for another is too late. */
static int ask_about(const char* path, const char* artist, const char* title, LyricsState state) {
	snprintf(now.path, sizeof(now.path), "%s", path);
	snprintf(now.artist, sizeof(now.artist), "%s", artist);
	snprintf(now.title, sizeof(now.title), "%s", title);
	free(now.lines);
	now.lines = NULL;
	now.count = 0;
	now.state = state;
	now.version++;
	return __atomic_add_fetch(&now.asked, 1, __ATOMIC_ACQ_REL);
}

bool Lyrics_find(const char* path, const char* artist, const char* title, int seconds) {
	Search s = {.duration_sec = seconds, .light = Dark_count()};
	if (!is_light())
		return false;
	snprintf(s.path, sizeof(s.path), "%s", path && path[0] == '/' ? path : "");
	snprintf(s.artist, sizeof(s.artist), "%s", artist);
	snprintf(s.title, sizeof(s.title), "%s", title);
	pthread_mutex_lock(&lock);
	const bool same = strcmp(now.path, s.path) == 0 && strcmp(now.artist, s.artist) == 0 && strcmp(now.title, s.title) == 0;
	if (!same)
		s.asked = ask_about(s.path, s.artist, s.title, LYRICS_SEARCHING);
	pthread_mutex_unlock(&lock);
	if (!same && !begin(&s))
		Lyrics_clear(); /* the next frame asks again */
	return true;
}

void Lyrics_expect(const char* path) {
	pthread_mutex_lock(&lock);
	if (strcmp(now.path, path) != 0)
		(void)ask_about(path, "", "", LYRICS_SEARCHING);
	pthread_mutex_unlock(&lock);
}

void Lyrics_prepare(const char* path, int duration_sec) {
	Search s = {.duration_sec = duration_sec, .ahead = true, .light = Dark_count()};
	if (!path || !path[0] || strlen(path) >= sizeof(s.path))
		return;
	pthread_mutex_lock(&lock);
	const bool known = singing_of(path) >= 0;
	if (!known)
		remember_singing(path, NULL); /* nothing yet; and nobody asks again */
	pthread_mutex_unlock(&lock);
	snprintf(s.path, sizeof(s.path), "%s", path);
	if (!known)
		(void)begin(&s);
}

bool Lyrics_ofFilm(const char* file) {
	char* text = file && file[0] ? File_read(file, CAPTIONS_MOST) : NULL;
	LyricLine* lines = text ? malloc(sizeof(*lines) * LINES_MOST) : NULL;
	const int count = lines ? Lrc_fromSRT(text, lines, LINES_MOST) : 0;
	free(text);
	if (count > 0)
		Lrc_finish(lines, count, 0);
	pthread_mutex_lock(&lock);
	(void)ask_about("", "", count > 0 ? file : "", count > 0 ? LYRICS_TIMED : LYRICS_NONE);
	if (count > 0) {
		now.lines = lines;
		now.count = count;
	} else
		free(lines);
	pthread_mutex_unlock(&lock);
	return count > 0;
}

void Lyrics_clear(void) {
	pthread_mutex_lock(&lock);
	(void)ask_about("", "", "", LYRICS_NONE);
	pthread_mutex_unlock(&lock);
}

void Lyrics_setDark(bool dark) {
	pthread_mutex_lock(&lock);
	if (dark && now.state == LYRICS_SEARCHING) /* whose they are is forgotten, so that they are asked for again */
		(void)ask_about("", "", "", LYRICS_NONE);
	else if (dark)
		__atomic_add_fetch(&now.asked, 1, __ATOMIC_ACQ_REL);
	pthread_mutex_unlock(&lock);
}

// ------------------------------------------------------------------ what is there

uint64_t Lyrics_getVersion(void) {
	pthread_mutex_lock(&lock);
	const uint64_t version = now.version;
	pthread_mutex_unlock(&lock);
	return version;
}

int Lyrics_getLineCount(void) {
	pthread_mutex_lock(&lock);
	const int count = now.count;
	pthread_mutex_unlock(&lock);
	return count;
}

bool Lyrics_getLine(int index, LyricLine* line) {
	pthread_mutex_lock(&lock);
	const bool there = index >= 0 && index < now.count;
	if (there)
		*line = now.lines[index];
	pthread_mutex_unlock(&lock);
	return there;
}

LyricsState Lyrics_getState(void) {
	pthread_mutex_lock(&lock);
	const LyricsState state = now.state;
	pthread_mutex_unlock(&lock);
	return state;
}
