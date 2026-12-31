#include "local_play.h"
#include "ahead.h"

#include <pthread.h>
#include <string.h>
#include <unistd.h>

#include "platform/platform.h"
#include "covers.h"
#include "folder.h"
#include "lyrics.h"
#include "news.h"
#include "page.h"
#include "online.h"
#include "goes_with.h"
#include "online_song.h"
#include "player.h"
#include "player_seek.h"
#include "playlist_file.h"
#include "settings.h"
#include "spectrum.h"
#include "wifi_rest.h"
#include "nxav/cue_sheet.h"
#include "nxnet/net_file.h"
#include "nxui/app/ui_language.h"
#include "playback/playback_service.h"

#define HEARD_MOST 32
/* The place in the song is written to the card when it is paused, when the next one begins and when the app is left.
 * In between only for the case that the app dies or the battery is empty: every write wears the card. */
#define WRITE_MS 300000
#define TRIES 3				  /* over songs that cannot be had (any more) */
#define BREAKS_AGAIN_MS 10000 /* one that breaks off again sooner than that is left */

static struct {
	Queue queue;
	bool shuffle, repeat;
	/* What the queue was made of. The folder's page may be somewhere else by the time a song starts. */
	char playlist[512], folder[512];
	char path[512]; /* of the song that plays */
	/* It began with a song from the net: what goes with that one comes after it, for as long as it is listened to. */
	bool grows;
	unsigned revision;
	/* What was heard before, in that order: with shuffle on, back leads there. */
	char heard[HEARD_MOST][512];
	int heard_count;
	unsigned stops; /* so often somebody wanted silence */
} play;

static struct {
	bool so;
	char path[512];
} failed;

static struct {
	char path[512];
	bool now;  /* what there is of it is being heard */
	int at_ms; /* so far it has come */
} broken;

static pthread_mutex_t mutex;
static pthread_once_t once = PTHREAD_ONCE_INIT;

static void make_lock(void) {
	pthread_mutexattr_t kind;
	pthread_mutexattr_init(&kind);
	pthread_mutexattr_settype(&kind, PTHREAD_MUTEX_RECURSIVE);
	pthread_mutex_init(&mutex, &kind);
	pthread_mutexattr_destroy(&kind);
}

static void lock(void) {
	pthread_once(&once, make_lock);
	pthread_mutex_lock(&mutex);
}

static bool try_lock(void) {
	pthread_once(&once, make_lock);
	return pthread_mutex_trylock(&mutex) == 0;
}

static void unlock(void) {
	pthread_mutex_unlock(&mutex);
}

/* The service's word on it, if it is a song that it speaks of */
static bool song_now(PlaybackSnapshot* now) {
	PlaybackService* service = PlaybackService_global();
	return service && PlaybackService_readSnapshot(service, now) && now->source == PLAYBACK_SOURCE_LOCAL;
}

static void changed(void) {
	__atomic_add_fetch(&play.revision, 1, __ATOMIC_RELEASE);
}

/* Somebody wants silence: a song that is being opened just then does not begin any more, and whoever has stopped it says so. */
static unsigned stops(void) {
	return __atomic_load_n(&play.stops, __ATOMIC_ACQUIRE);
}

static void set_grows(bool grows) {
	__atomic_store_n(&play.grows, grows, __ATOMIC_RELEASE);
}

/* ------------------------------------------------------------- opening a song */

static void write_place(const char* path, int position_ms) {
	PlaybackSnapshot now;
	ResumePlace place = {.kind = play.playlist[0] ? RESUME_PLAYLIST : RESUME_FOLDER, .index = play.queue.at, .position_ms = position_ms};
	snprintf(place.path, sizeof(place.path), "%s", path);
	snprintf(place.name, sizeof(place.name), "%s", song_now(&now) && now.title[0] ? now.title : Folder_nameOf(path));
	snprintf(place.playlist, sizeof(place.playlist), "%s", play.playlist);
	if (play.folder[0])
		snprintf(place.folder, sizeof(place.folder), "%s", play.folder);
	else if (!play.playlist[0] && !OnlineSong_is(path))
		Folder_above(path, place.folder, sizeof(place.folder));
	Resume_keep(&place);
}

static void remember_heard(const char* path) {
	if (play.heard_count == HEARD_MOST)
		memmove(play.heard[0], play.heard[1], sizeof(play.heard[0]) * (size_t)--play.heard_count);
	snprintf(play.heard[play.heard_count++], sizeof(play.heard[0]), "%s", path);
}

/* How far the song that plays has come, as it was seen last: once it is left nobody can say any more. */
static struct {
	char path[512];
	float part;
} heard_of;

static void song_left(void) {
	if (heard_of.path[0])
		GoesWith_left(heard_of.path, heard_of.part);
	heard_of.path[0] = '\0';
}

/* Opens it here and now, and plays it. With several skips in a row each one moves the place in the queue, but only the
 * last one is opened, and one that has been replaced already makes no sound. Nothing for the eye belongs in here: this
 * happens in the dark as well.
 *
 * The lock, held once, is let go while the player opens the song: from the net that takes a second, and whoever paints a
 * page asks for the queue in every pass. It may be another queue afterwards. */
static bool open_song(const char* of_the_queue, int position_ms, bool goes_back) {
	PlaybackService* service = PlaybackService_global();
	const unsigned before = stops();
	char path[512];
	if (PlaybackService_replacementQueued(service))
		return true;
	snprintf(path, sizeof(path), "%s", of_the_queue);
	unlock();
	Player_setPlaybackProfile(PLAYER_PROFILE_MUSIC); /* before there is a decoder */
	const bool there = Player_loadAt(path, position_ms) == 0;
	lock();
	if (stops() != before || PlaybackService_replacementQueued(service))
		return true;
	if (!there)
		return false;
	if (play.path[0] && !goes_back && strcmp(play.path, path) != 0)
		remember_heard(play.path);
	song_left();
	broken.now = false;
	snprintf(play.path, sizeof(play.path), "%s", path);
	Player_play();
	PlaybackService_setActiveSource(service, PLAYBACK_SOURCE_LOCAL);
	write_place(path, position_ms);
	return true;
}

/* The same without waiting for it: the page shows the song at once while the service opens it. One that cannot be
 * played ends in PLAYBACK_STATE_ERROR, and the page goes back to where it came from. */
static bool open_later(const char* path, int position_ms) {
	PlaybackItem item = {.source = PLAYBACK_SOURCE_LOCAL, .position_ms = position_ms};
	const bool online = OnlineSong_is(path);
	char room[1024];
	if (strlen(path) >= sizeof(item.uri) || (!online && access(CueSheet_onCard(path, room, sizeof(room)), R_OK) != 0))
		return false;
	PlaybackService_stableIdOfPath(item.stable_id, path);
	snprintf(item.uri, sizeof(item.uri), "%s", path);
	/* what its tags are going to say, as far as somebody has read them already */
	if (online)
		OnlineSong_names(path, item.title, sizeof(item.title), item.secondary_title, sizeof(item.secondary_title));
	else if (!Covers_names(path, item.title, sizeof(item.title), item.secondary_title, sizeof(item.secondary_title)) || !item.title[0])
		Folder_title(Folder_nameOf(path), item.title, sizeof(item.title));
	return PlaybackService_load(PlaybackService_global(), &item);
}

/* The one the queue is at, chosen by somebody who looks at the screen */
static bool begin(int position_ms) {
	PlaybackService* service = PlaybackService_global();
	const QueueSong* song = Queue_now(&play.queue);
	if (!song)
		return false;
	if (PlaybackService_activeSource(service) != PLAYBACK_SOURCE_LOCAL)
		PlaybackService_stopActive(service);
	if (!open_later(song->path, position_ms) && !open_song(song->path, position_ms, false))
		return false;
	PlaybackService_setActiveSource(service, PLAYBACK_SOURCE_LOCAL);
	Spectrum_init();
	Dark_touched();
	Awake_forPlaying(true);
	return true;
}

/* ------------------------------------------------------------- a new queue */

static void made_of(const char* playlist, const char* folder, bool grows) {
	snprintf(play.playlist, sizeof(play.playlist), "%s", playlist);
	snprintf(play.folder, sizeof(play.folder), "%s", folder);
	set_grows(grows);
	changed();
}

static bool is_at(const char* path) {
	const QueueSong* song = Queue_now(&play.queue);
	return song && strcmp(song->path, path) == 0;
}

/* False: `song` is not in there */
static bool take_folder(const char* folder, const char* song) {
	(void)Queue_ofFolder(&play.queue, folder, song);
	made_of("", folder, false);
	return !song || is_at(song);
}

/* Under the lock: it is let go. `path`: what is said not to play if it does not */
static bool finish(bool started, const char* path) {
	if (!started) {
		failed.so = true;
		snprintf(failed.path, sizeof(failed.path), "%s", path ? path : ""); /* it may be the queue's own */
		Queue_free(&play.queue);
	}
	unlock();
	return started;
}

bool LocalPlay_folder(const char* folder, const char* song) {
	lock();
	if (!take_folder(folder, song)) { /* a link, which is passed over there */
		Queue_free(&play.queue);
		(void)Queue_add(&play.queue, song, Folder_nameOf(song), Player_detectFormat(song));
	}
	return finish(begin(0), song);
}

bool LocalPlay_song(const char* path) {
	char folder[512];
	Folder_above(path, folder, sizeof(folder));
	return LocalPlay_folder(folder, path);
}

static bool take_songs(const QueueSong* songs, int count, int first) {
	Queue_free(&play.queue);
	for (int i = 0; i < count; i++)
		if (!Queue_add(&play.queue, songs[i].path, songs[i].name, songs[i].format))
			break;
	play.queue.at = first > 0 && first < play.queue.count ? first : 0;
	return play.queue.count > 0;
}

bool LocalPlay_playlist(const char* path, const QueueSong* songs, int count, int first) {
	lock();
	const bool there = take_songs(songs, count, first);
	made_of(path, "", false);
	return finish(there && begin(0), there ? Queue_now(&play.queue)->path : "");
}

bool LocalPlay_online(const char* path, int position_ms) {
	QueueSong song = {.format = AUDIO_FORMAT_M4A};
	snprintf(song.path, sizeof(song.path), "%s", path);
	OnlineSong_names(path, song.name, sizeof(song.name), NULL, 0);
	lock();
	const bool there = take_songs(&song, 1, 0);
	made_of("", "", true);
	GoesWith_begin(path);
	return finish(there && begin(position_ms), path);
}

static bool go_on_with_playlist(const ResumePlace* place) {
	QueueSong* songs = malloc(sizeof(*songs) * QUEUE_MOST);
	const int count = songs ? Playlist_read(place->playlist, songs, QUEUE_MOST) : 0;
	const bool there = take_songs(songs, count, 0);
	free(songs);
	(void)Queue_goTo(&play.queue, place->path);
	made_of(place->playlist, "", false);
	return there;
}

/* A song that is gone leaves its place to another one, from its beginning. */
bool LocalPlay_goOn(const ResumePlace* place) {
	char folder[512];
	if (place->kind == RESUME_FOLDER && OnlineSong_is(place->path))
		return LocalPlay_online(place->path, place->position_ms);
	lock();
	if (place->kind == RESUME_PLAYLIST) {
		(void)go_on_with_playlist(place);
	} else if (!take_folder(place->folder, place->path) && access(CueSheet_onCard(place->path, folder, sizeof(folder)), R_OK) == 0) {
		/* it was moved, or the queue was longer than it can be now */
		Folder_above(place->path, folder, sizeof(folder));
		(void)take_folder(folder, place->path);
	}
	return finish(begin(is_at(place->path) ? place->position_ms : 0), place->path);
}

void LocalPlay_noteFailure(void) {
	PlaybackSnapshot now;
	if (PlaybackService_readSnapshot(PlaybackService_global(), &now) && now.state == PLAYBACK_STATE_ERROR) {
		failed.so = true;
		snprintf(failed.path, sizeof(failed.path), "%s", now.uri);
	}
}

const char* LocalPlay_takeFailure(void) {
	const bool so = failed.so;
	failed.so = false;
	return !so ? NULL : OnlineSong_is(failed.path) ? N_("This song cannot be had now")
												   : N_("This file cannot be played");
}

void LocalPlay_drop(void) {
	lock();
	Queue_free(&play.queue);
	play.heard_count = 0;
	play.path[0] = '\0';
	unlock();
	Awake_forPlaying(false);
}

/* ------------------------------------------------------------- from song to song, on the service's thread */

typedef enum { NONE_THERE,
			   STARTED,
			   FAILED } Outcome;

static Outcome go(int step, bool shuffle) {
	for (int i = 0; i < TRIES; i++) {
		const int index = Queue_go(&play.queue, step, shuffle);
		if (index < 0)
			return i ? FAILED : NONE_THERE;
		char path[512];
		snprintf(path, sizeof(path), "%s", play.queue.songs[index].path);
		if (open_song(path, 0, false))
			return STARTED;
		if (!OnlineSong_is(path)) /* it is passed over: that is not to look as if it had never been there */
			News_tell(N_("Cannot be played: %s"), Folder_nameOf(path));
	}
	return FAILED;
}

/* With shuffle on, to what was heard before, as far as it is still in the queue */
static Outcome go_back(void) {
	Outcome outcome = NONE_THERE;
	if (!play.shuffle || !play.heard_count)
		return go(-1, false);
	while (play.heard_count && outcome != STARTED) {
		const char* path = play.heard[--play.heard_count];
		if (Queue_goTo(&play.queue, path))
			outcome = open_song(path, 0, true) ? STARTED : FAILED;
	}
	return outcome;
}

/* The song is over. False: that was the last one. */
static bool go_on(void) {
	const QueueSong* song = Queue_now(&play.queue);
	if (song && play.repeat)
		return open_song(song->path, 0, false);
	return go(1, play.shuffle) == STARTED;
}

/* Tells the service what became of what it was to do. One that is replaced already stays open: the command behind it
 * goes on from there. `before`: stops(), before it was done. */
static void tell(Outcome outcome, unsigned before) {
	PlaybackService* service = PlaybackService_global();
	if (stops() != before)
		return;
	if (outcome == NONE_THERE)
		PlaybackService_cancelTransition(service, PLAYBACK_SOURCE_LOCAL);
	else if (outcome == FAILED)
		PlaybackService_completeTransition(service, PLAYBACK_SOURCE_LOCAL, false, -1);
	else if (PlaybackService_isTransitioning(service) && !PlaybackService_replacementQueued(service))
		PlaybackService_completeTransition(service, PLAYBACK_SOURCE_LOCAL, true, 0);
}

void LocalPlay_command(const PlaybackCommand* command) {
	PlaybackSnapshot now;
	const unsigned before = stops();
	switch (command->type) {
	case PLAYBACK_CMD_LOAD:
		lock();
		const bool opened = open_song(command->data.item.uri, command->data.item.position_ms, false);
		unlock();
		tell(opened ? STARTED : FAILED, before);
		break;
	case PLAYBACK_CMD_NEXT:
	case PLAYBACK_CMD_PREVIOUS:
		lock();
		/* The song after this one may be heard already without anybody having noticed (in the dark that takes up to a
		 * second): then the next one is the one after that. */
		if (Player_follows())
			(void)go_on();
		const Outcome outcome = command->type == PLAYBACK_CMD_NEXT ? go(1, play.shuffle) : go_back();
		unlock();
		tell(outcome, before);
		break;
	case PLAYBACK_CMD_SEEK_ABSOLUTE:
	case PLAYBACK_CMD_SEEK_RELATIVE: /* the service has worked out where that is */
		if (PlaybackService_readSnapshot(PlaybackService_global(), &now))
			Player_seek(now.position_ms);
		break;
	case PLAYBACK_CMD_PLAY:
		(void)Player_play();
		break;
	case PLAYBACK_CMD_PAUSE:
		Player_pause();
		break;
	case PLAYBACK_CMD_TOGGLE_PAUSE:
		Player_togglePause();
		break;
	case PLAYBACK_CMD_SET_SPEED:
		Player_setPlaybackSpeed(command->data.speed);
		break;
	case PLAYBACK_CMD_STOP:
		Player_stop();
		break;
	default:
		break;
	}
}

/* ------------------------------------------------------------- what the buttons ask for */

/* A skip is meant for the queue, whichever song it has come to by then; all else for this song. */
static void ask(PlaybackCommandType type, int position_ms) {
	PlaybackSnapshot now;
	if (!LocalPlay_isActive() || !song_now(&now))
		return;
	PlaybackCommand command = {.type = type};
	command.session_id = type == PLAYBACK_CMD_NEXT || type == PLAYBACK_CMD_PREVIOUS ? 0 : now.session_id;
	command.data.position_ms = position_ms;
	(void)PlaybackService_submit(PlaybackService_global(), &command);
}

void LocalPlay_next(void) {
	ask(PLAYBACK_CMD_NEXT, 0);
}

void LocalPlay_previous(void) {
	ask(PLAYBACK_CMD_PREVIOUS, 0);
}

void LocalPlay_pauseOrPlay(void) {
	ask(PLAYBACK_CMD_TOGGLE_PAUSE, 0);
}

void LocalPlay_seek(int position_ms) {
	PlayerSeek_reset();
	ask(PLAYBACK_CMD_SEEK_ABSOLUTE, position_ms);
}

bool LocalPlay_isActive(void) {
	PlaybackSnapshot now;
	return song_now(&now) && now.state != PLAYBACK_STATE_STOPPED && now.state != PLAYBACK_STATE_ERROR;
}

void LocalPlay_path(char* path, size_t size) {
	lock();
	snprintf(path, size, "%s", play.path);
	unlock();
}

void LocalPlay_modes(bool* shuffle, bool* repeat) {
	*shuffle = play.shuffle;
	*repeat = play.repeat;
}

void LocalPlay_setModes(bool shuffle, bool repeat) {
	play.shuffle = shuffle;
	play.repeat = repeat;
}

void LocalPlay_stop(void) {
	PlaybackSnapshot now;
	lock();
	if (song_now(&now) && (now.state == PLAYBACK_STATE_PLAYING || now.state == PLAYBACK_STATE_PAUSED))
		Resume_moved(now.position_ms);
	__atomic_add_fetch(&play.stops, 1, __ATOMIC_ACQ_REL);
	unlock();
	Player_stop(); /* this may have to wait for one that is being opened */
}

/* ------------------------------------------------------------- the queue */

bool LocalPlay_hasQueue(void) {
	lock();
	const bool has = play.queue.count > 0 && PlaybackService_activeSource(PlaybackService_global()) == PLAYBACK_SOURCE_LOCAL;
	unlock();
	return has;
}

void LocalPlay_place(int* number, int* count) {
	*number = play.queue.at + 1;
	*count = play.queue.count;
}

unsigned LocalPlay_revision(void) {
	return __atomic_load_n(&play.revision, __ATOMIC_ACQUIRE);
}

unsigned LocalPlay_stamp(void) {
	lock();
	const unsigned stamp = LocalPlay_revision() * 1024u + (unsigned)play.queue.at;
	unlock();
	return stamp;
}

int LocalPlay_queue(QueueSong* songs, int most, int* now) {
	lock();
	const int count = play.queue.count < most ? play.queue.count : most;
	if (count)
		memcpy(songs, play.queue.songs, sizeof(*songs) * (size_t)count);
	*now = play.queue.at;
	unlock();
	return count;
}

int LocalPlay_comesNext(QueueSong* songs, int* index, int most) {
	int count = 0;
	lock();
	for (; count < most; count++) {
		index[count] = Queue_look(&play.queue, count + 1, play.shuffle);
		if (index[count] < 0)
			break;
		songs[count] = play.queue.songs[index[count]];
	}
	unlock();
	return count;
}

bool LocalPlay_around(char* previous, char* next, size_t size) {
	if (!try_lock())
		return false;
	const QueueSong *before = Queue_song(&play.queue, Queue_look(&play.queue, -1, false)),
					*after = Queue_song(&play.queue, Queue_look(&play.queue, 1, play.shuffle));
	const bool heard = play.shuffle && play.heard_count > 0 && play.queue.count > 0;
	snprintf(previous, size, "%s", heard ? play.heard[play.heard_count - 1] : before ? before->path
																					 : "");
	snprintf(next, size, "%s", after ? after->path : "");
	unlock();
	return true;
}

bool LocalPlay_playAt(int index) {
	lock();
	bool started = index >= 0 && index < play.queue.count;
	if (started) {
		play.queue.at = index;
		started = begin(0);
	}
	unlock();
	return started;
}

void LocalPlay_removeAt(int index) {
	lock();
	if (Queue_remove(&play.queue, index))
		changed();
	unlock();
}

bool LocalPlay_addNext(const char* path, const char* name) {
	lock();
	const bool added = LocalPlay_hasQueue() && Queue_addNext(&play.queue, path, name);
	if (added)
		changed();
	unlock();
	return added;
}

/* What is fetched ahead in the dark: fetch_ahead() */
static struct {
	Ahead plan;
	uint32_t silent_since; /* 0: the net answers */
	int lasts_s;		   /* so long there is music without it */
	bool wants;			   /* something is to be fetched now or soon */
} ahead;

bool LocalPlay_wantsNet(void) {
	return __atomic_load_n(&ahead.wants, __ATOMIC_ACQUIRE);
}

/* ------------------------------------------------------------- songs that go with this one */

bool LocalPlay_goesOnAlike(void) {
	return __atomic_load_n(&play.grows, __ATOMIC_ACQUIRE);
}

void LocalPlay_goOnAlike(void) {
	lock();
	if (play.queue.count) {
		Queue_cut(&play.queue);
		char about[700];
		PlaybackSnapshot now;
		const char* path = play.queue.songs[play.queue.at].path;
		const bool known = !OnlineSong_is(path) && song_now(&now); /* one of the card is found by its name */
		snprintf(about, sizeof(about), known ? "%s %s" : "%s", known ? now.title : path, known ? now.secondary_title : "");
		GoesWith_begin(about);
		set_grows(true);
		changed();
	}
	unlock();
}

#define NEARLY_OVER 2		 /* songs are left: it is time for more */
#define AHEAD_IN_THE_DARK 13 /* while the net is there anyway: as many as are fetched for (core/ahead.h) */
#define HEARD_KEPT 30		 /* so many stay, to go back to */

/* The last one of a queue that grows, when it is there or nearly so */
static const char* end_of_queue(void) {
	const Queue* q = &play.queue;
	const int left = q->count - 1 - q->at, few = Dark_is() && ahead.plan.fetches && LocalPlay_wantsNet() ? AHEAD_IN_THE_DARK : NEARLY_OVER;
	return play.grows && q->count > 0 && q->count < QUEUE_MOST && left < few ? q->songs[q->count - 1].path : NULL;
}

static bool is_in_queue(const char* id) {
	char other[ONLINE_SONG_ID];
	for (int i = 0; i < play.queue.count; i++)
		if (OnlineSong_id(play.queue.songs[i].path, other) && strcmp(id, other) == 0)
			return true;
	return false;
}

/* The net is asked without the lock. */
static void grow(void) {
	static QueueSong more[GOES_WITH_MOST], before[QUEUE_MOST];
	char last[512], about[512], id[ONLINE_SONG_ID];
	PlaybackSnapshot now;
	int before_count = 0;
	lock();
	const char* end = end_of_queue();
	snprintf(last, sizeof(last), "%s", end ? end : "");
	if (end)
		memcpy(before, play.queue.songs, sizeof(before[0]) * (size_t)(before_count = play.queue.count));
	unlock();
	if (!last[0])
		return;
	snprintf(about, sizeof(about), "%s", last);
	if (!OnlineSong_is(last)) /* one of the card is found by its name */
		snprintf(about, sizeof(about), "%s %s", song_now(&now) ? now.title : "", now.secondary_title);
	if (!WifiRest_isThere()) {
		WifiRest_wanted();
		return;
	}
	const int count = GoesWith_more(about, before, before_count, more, GOES_WITH_MOST);
	if (!count)
		return;
	lock();
	end = end_of_queue();
	if (end && strcmp(end, last) == 0) { /* nobody has chosen another queue meanwhile */
		const int was = play.queue.count;
		for (int i = 0; i < count; i++)
			if (OnlineSong_id(more[i].path, id) && !is_in_queue(id))
				(void)Queue_add(&play.queue, more[i].path, more[i].name, more[i].format);
		set_grows(play.queue.count > was);
		ahead.plan.fetches = true; /* and their sound with them, now that the net is there */
		Queue_forgetHeard(&play.queue, HEARD_KEPT);
		changed();
	}
	unlock();
}

/* ------------------------------------------------------------- the next one, in time */

/* What go_on() is going to choose is told to the player before the end: it follows this song without a gap then. */
#define EXPECT_MS 15000
#define JOIN_MS 62000	/* and when it is mixed in, both are listened to before */
#define PREPARE_MS 8000 /* so far into a song it is not one of many that are skipped over */

/* In the dark nobody skips about, and songs from the net are fetched for the better part of an hour at once (ahead.h). With the
 * lock held; the net is only told what is wanted. */
#define RETRY_MS 45000u				/* nobody has answered: the Wi-Fi is not to be awake for that all the time */
#define ROOM_FOR_OTHERS (12u << 20) /* this song and the last one */

static void fetch_ahead(const PlaybackSnapshot* now) {
	AheadSong songs[AHEAD_SONGS];
	int index[AHEAD_SONGS], count = 0;
	const bool dark = Dark_is() && !play.repeat;
	for (; dark && count < AHEAD_SONGS; count++) {
		index[count] = Queue_look(&play.queue, count + 1, play.shuffle);
		const QueueSong* song = Queue_song(&play.queue, index[count]);
		if (!song)
			break; /* the queue ends here, for now */
		songs[count] = (AheadSong){.here = true, .online = OnlineSong_is(song->path)};
		if (songs[count].online) {
			songs[count].here = Online_isWhole(song->path);
			songs[count].bytes = Online_sizeOf(song->path);
		}
	}
	const int left_s = (now->duration_ms - now->position_ms) / 1000;
	const bool fetched = ahead.plan.fetches;
	const int which = dark ? Ahead_choose(&ahead.plan, songs, count, left_s, (int64_t)Online_memory() - ROOM_FOR_OTHERS, NetFile_waits()) : -1;
	if (!dark)
		ahead.plan.fetches = true; /* the first time as soon as it gets dark: the Wi-Fi is awake then anyway */
	ahead.lasts_s = Ahead_lasts(songs, count, left_s);
	__atomic_store_n(&ahead.wants, which >= 0, __ATOMIC_RELEASE);
	if (fetched && !ahead.plan.fetches)
		ahead.silent_since = 0;
	if (which < 0 || !WifiRest_isThere())
		return;
	const char* path = Queue_song(&play.queue, index[which])->path;
	const uint32_t ticks = SDL_GetTicks();
	const bool again = ahead.silent_since && ticks - ahead.silent_since > RETRY_MS;
	const OnlineReady is = again ? Online_again(path) : Online_prepare(path);
	if (is == ONLINE_GONE) {
		LocalPlay_removeAt(index[which]); /* the one after it gets its turn */
	} else if (is == ONLINE_SILENT) {
		ahead.silent_since = !ahead.silent_since || again ? ticks | 1 : ahead.silent_since;
	}
}

/* The next one, if it can be opened ahead without waiting for the net; one from there is fetched meanwhile. */
static const QueueSong* ready_or_fetched(int index) {
	const QueueSong* next = Queue_song(&play.queue, index);
	if (!next || !OnlineSong_is(next->path) || Online_isWhole(next->path))
		return next;
	if (!WifiRest_isThere()) {
		WifiRest_wanted();
		return NULL;
	}
	const OnlineReady is = Online_prepare(next->path);
	if (is == ONLINE_GONE)
		LocalPlay_removeAt(index); /* the one after it gets its turn */
	return is == ONLINE_READY ? next : NULL;
}

/* Under the lock. A song from the net that breaks off in its middle, and of which no more will come: what there is of it is heard, and then the rest,
 * from wherever it can be had by then. */
static bool breaks_off(const PlaybackSnapshot* now) {
	const bool known = strcmp(broken.path, now->uri) == 0;
	if (known && broken.now) {
		broken.at_ms = now->position_ms;
		return true;
	}
	if ((known && now->position_ms < broken.at_ms + BREAKS_AGAIN_MS) || !Online_breaksOff(now->uri))
		return false;
	snprintf(broken.path, sizeof(broken.path), "%s", now->uri);
	broken.at_ms = now->position_ms;
	broken.now = true;
	return true;
}

/* Under the lock, when it has come to an end. False: that was the end of the song. */
static bool take_up(void) {
	const QueueSong* song = Queue_now(&play.queue);
	const bool so = broken.now && !Player_follows() && song && strcmp(song->path, broken.path) == 0;
	broken.now = false;
	if (!so)
		return false;
	Log_info("it broke off at %d s: the rest of it from there\n", broken.at_ms / 1000);
	heard_of.path[0] = '\0'; /* it is not over */
	return open_song(broken.path, broken.at_ms, false);
}

static void look_ahead(const PlaybackSnapshot* now) {
	lock();
	if (breaks_off(now)) {
		Player_expect(NULL);
		unlock();
		return;
	}
	const int join = Settings_get(SET_JOIN);
	Player_setJoin(join);
	const bool soon = now->duration_ms - now->position_ms < (join == JOIN_NONE ? EXPECT_MS : JOIN_MS) || Player_nearEnd();
	const bool settled = now->position_ms > PREPARE_MS;
	int index = -1;
	if (soon || settled)
		index = play.repeat ? play.queue.at : Queue_look(&play.queue, 1, play.shuffle);
	/* One from the net is fetched early on, together with this one: then the radio can rest. */
	const QueueSong* next = ready_or_fetched(index);
	if (settled)
		fetch_ahead(now);
	Player_expect(next && soon ? next->path : NULL);
	/* once it is open, and they are to be joined on the beat: where are the words, not to cut them off */
	const int next_ms = join == JOIN_BEAT && next && soon ? Player_expectedMs(next->path) : 0;
	if (next_ms > 0) {
		Lyrics_prepare(now->uri, now->duration_ms / 1000);
		Lyrics_prepare(next->path, next_ms / 1000);
	}
	unlock();
}

static void end_song(void) {
	PlaybackService* service = PlaybackService_global();
	heard_of.part = 1.0f;
	const unsigned before = stops();
	/* one that follows by itself is there already: nothing to show between the two */
	const bool shown = !Player_follows() && PlaybackService_beginTransition(service, PLAYBACK_SOURCE_LOCAL, PLAYBACK_CMD_NEXT);
	lock();
	const bool goes_on = take_up() || go_on();
	unlock();
	if (goes_on) {
		if (shown)
			tell(STARTED, before);
		return;
	}
	if (shown)
		PlaybackService_completeTransition(service, PLAYBACK_SOURCE_LOCAL, false, 0);
	Player_stop();
	Resume_forget();
	PlaybackService_setActiveSource(service, PLAYBACK_SOURCE_NONE);
}

void LocalPlay_tick(bool song_ended) {
	static uint32_t written_at;
	static bool moved; /* since then */
	PlaybackSnapshot now;
	if (song_ended)
		end_song();
	if (!song_now(&now))
		return;
	const uint32_t ticks = SDL_GetTicks();
	const bool plays = now.state != PLAYBACK_STATE_STOPPED && now.state != PLAYBACK_STATE_ERROR && now.state != PLAYBACK_STATE_PAUSED;
	if ((plays && ticks - written_at > WRITE_MS) || (now.state == PLAYBACK_STATE_PAUSED && moved)) {
		Resume_moved(now.position_ms);
		written_at = ticks;
		moved = false;
	}
	if (!plays)
		return;
	moved = true;
	if (OnlineSong_is(now.uri) && now.duration_ms > 0) {
		snprintf(heard_of.path, sizeof(heard_of.path), "%s", now.uri);
		heard_of.part = (float)now.position_ms / (float)now.duration_ms;
	}
	grow();
	if (now.state == PLAYBACK_STATE_PLAYING)
		look_ahead(&now);
}
