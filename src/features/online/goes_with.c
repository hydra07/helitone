#include "goes_with.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "platform/platform.h"
#include "folder.h"
#include "nxapi/next_songs.h"
#include "online.h"
#include "online_song.h"

#define TASTE_FILE APP_DATA "/taste.txt"
#define LIKED_MOST 64
#define ENOUGH 0.5f /* so much of a song was heard: it may be asked about */
#define AGAIN_S 20	/* after a question nobody has answered */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Taste taste;
static bool taste_read;
static char (*liked)[512]; /* this evening, the first one it began with */
static int liked_count;
static uint32_t dice;

static uint32_t hours_now(void) {
	return (uint32_t)(time(NULL) / 3600);
}

/* Under the lock, as all that follows */
static void read_taste(void) {
	char line[96];
	if (taste_read)
		return;
	taste_read = true;
	dice = (uint32_t)time(NULL);
	FILE* file = fopen(TASTE_FILE, "r");
	while (file && fgets(line, sizeof(line), file))
		(void)Taste_read(&taste, line);
	if (file)
		fclose(file);
}

static void add_liked(const char* song) {
	if (!liked && !(liked = calloc(LIKED_MOST, sizeof(*liked))))
		return;
	if (liked_count == LIKED_MOST) /* the first one stays */
		memmove(liked[1], liked[2], sizeof(liked[0]) * (size_t)(--liked_count - 1));
	snprintf(liked[liked_count++], sizeof(liked[0]), "%s", song);
}

static void note(const char* path, TasteEvent event, float part) {
	char id[ONLINE_SONG_ID], name[260], singer[160];
	if (!OnlineSong_id(path, id))
		return;
	read_taste();
	OnlineSong_names(path, name, sizeof(name), singer, sizeof(singer));
	Taste_note(&taste, id, singer, event, part, hours_now());
}

void GoesWith_begin(const char* song) {
	pthread_mutex_lock(&lock);
	liked_count = 0;
	add_liked(song);
	note(song, TASTE_CHOSEN, 0.0f);
	pthread_mutex_unlock(&lock);
}

void GoesWith_left(const char* path, float part) {
	pthread_mutex_lock(&lock);
	note(path, TASTE_HEARD, part);
	if (part >= ENOUGH && OnlineSong_is(path) && liked_count && strcmp(liked[liked_count - 1], path) != 0 && strcmp(liked[0], path) != 0)
		add_liked(path);
	pthread_mutex_unlock(&lock);
}

void GoesWith_kept(const char* id) {
	pthread_mutex_lock(&lock);
	read_taste();
	Taste_note(&taste, id, "", TASTE_KEPT, 0.0f, hours_now());
	pthread_mutex_unlock(&lock);
}

void GoesWith_keep(void) {
	char line[96];
	pthread_mutex_lock(&lock);
	FILE* file = taste.changed ? (Folder_make(APP_DATA), File_begin(TASTE_FILE)) : NULL;
	for (int i = 0; file && i < taste.count; i++)
		if (Taste_line(&taste.songs[i], line, sizeof(line)))
			fprintf(file, "%s\n", line);
	if (file && File_end(file, TASTE_FILE, false))
		taste.changed = false;
	pthread_mutex_unlock(&lock);
}

void GoesWith_forget(void) {
	pthread_mutex_lock(&lock);
	read_taste();
	taste.changed = taste.changed || taste.count;
	taste.count = 0;
	pthread_mutex_unlock(&lock);
}

/* ------------------------------------------------------------- the question */

/* All the lists are fetched by one job, one after the other over one connection: the Wi-Fi is woken once for them. */
typedef struct {
	char about[NEXT_SEEDS][512];
	float weight[NEXT_SEEDS];
	OnlineAnswer* answers[NEXT_SEEDS];
	int count;
} Question;

static Job* asked;

static void drop_question(void* data) {
	Question* q = data;
	for (int i = 0; q && i < q->count; i++)
		Online_drop(q->answers[i]);
	free(q);
}

static void ask_all(void* data, volatile bool* stop) {
	Question* q = data;
	for (int i = 0; i < q->count && !*stop; i++)
		q->answers[i] = Online_answer(ONLINE_LIKE_THIS, q->about[i], stop);
}

static Job* begin_asking(const char* last) {
	int at[NEXT_SEEDS];
	Question* q = calloc(1, sizeof(*q));
	if (!q)
		return NULL;
	pthread_mutex_lock(&lock);
	read_taste();
	q->count = NextSongs_seeds(liked_count, &dice, at, q->weight);
	for (int i = 0; i < q->count; i++)
		snprintf(q->about[i], sizeof(q->about[i]), "%s", liked[at[i]]);
	pthread_mutex_unlock(&lock);
	if (!q->count) { /* a queue that was made before anybody has listened */
		snprintf(q->about[0], sizeof(q->about[0]), "%s", last);
		q->weight[q->count++] = 1.0f;
	}
	return Job_start(ask_all, q, drop_question);
}

/* One of SoundCloud has its picture in its path. */
static bool as_it_was(const Question* q, const char* id, char* path, size_t size) {
	char other[ONLINE_SONG_ID];
	if (OnlineSong_cloud(id))
		for (int i = 0; i < q->count; i++)
			for (int k = 0; q->answers[i] && k < q->answers[i]->count; k++)
				if (OnlineSong_id(q->answers[i]->items[k].path, other) && strcmp(id, other) == 0) {
					snprintf(path, size, "%s", q->answers[i]->items[k].path);
					return true;
				}
	return false;
}

static int choose(Question* q, const QueueSong* before, int before_count, QueueSong* songs, int most) {
	static NextSong known[NEXT_KNOWN];
	static char names[NEXT_KNOWN][2][260]; /* too large for this thread's stack */
	NextList lists[NEXT_SEEDS];
	NextSong* all[NEXT_SEEDS] = {NULL};
	const NextSong* out[GOES_WITH_MOST];
	int list_count = 0, known_count = 0;
	for (int i = before_count > NEXT_KNOWN ? before_count - NEXT_KNOWN : 0; i < before_count; i++, known_count++) {
		char* name = names[known_count][0];
		OnlineSong_names(before[i].path, name, 260, names[known_count][1], 160);
		if (!OnlineSong_is(before[i].path)) { /* "Singer - Song.flac", or only "Song.flac" */
			Folder_title(before[i].name, name, 260);
			names[known_count][1][0] = '\0';
			char* song = strstr(name, " - ");
			name = song ? song + 3 : name;
		}
		known[known_count] = (NextSong){"", name, names[known_count][1], 0};
	}
	for (int i = 0; i < q->count; i++) {
		const OnlineAnswer* a = q->answers[i];
		if (!a || !a->count || !(all[i] = calloc((size_t)a->count, sizeof(NextSong))))
			continue;
		int count = 0;
		for (int k = 0; k < a->count; k++) {
			static char ids[NEXT_SEEDS][64][ONLINE_SONG_ID];
			if (count < 64 && OnlineSong_id(a->items[k].path, ids[i][count])) {
				all[i][count] = (NextSong){ids[i][count], a->items[k].title, a->items[k].singer, a->items[k].seconds};
				count++;
			}
		}
		lists[list_count++] = (NextList){all[i], count, q->weight[i]};
	}
	pthread_mutex_lock(&lock);
	int count = NextSongs_choose(&taste, lists, list_count, known, known_count, hours_now(), &dice, out, most < GOES_WITH_MOST ? most : GOES_WITH_MOST);
	pthread_mutex_unlock(&lock);
	int taken = 0;
	for (int i = 0; i < count; i++) {
		OnlineItem item = {.seconds = out[i]->seconds};
		if (!as_it_was(q, out[i]->id, item.path, sizeof(item.path)) && !OnlineSong_path(item.path, sizeof(item.path), out[i]->id, out[i]->name, out[i]->singer, true))
			continue;
		snprintf(item.title, sizeof(item.title), "%s", out[i]->name);
		Online_track(&item, &songs[taken++]);
	}
	for (int i = 0; i < NEXT_SEEDS; i++)
		free(all[i]);
	return taken;
}

int GoesWith_more(const char* last, const QueueSong* before, int before_count, QueueSong* songs, int most) {
	static time_t not_before;
	if (!asked) {
		if (time(NULL) < not_before)
			return 0;
		not_before = time(NULL) + AGAIN_S;
		asked = begin_asking(last);
		return 0;
	}
	if (!Job_done(asked))
		return 0;
	Question* q = Job_take(&asked);
	bool answered = false;
	for (int i = 0; q && i < q->count; i++)
		answered = answered || (q->answers[i] && q->answers[i]->answered);
	const int count = answered ? choose(q, before, before_count, songs, most) : 0;
	drop_question(q);
	if (count)
		not_before = 0;
	return count || !answered ? count : -1;
}

void GoesWith_quit(void) {
	GoesWith_keep();
	Job_leave(&asked);
	pthread_mutex_lock(&lock);
	free(liked);
	liked = NULL;
	liked_count = 0;
	pthread_mutex_unlock(&lock);
}
