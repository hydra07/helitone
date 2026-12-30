#include "phone_source.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform/platform.h"
#include "player.h"
#include "settings.h"

#define KNOWN_FILE APP_DATA "/phones.txt" /* a line each: its number, a tab, its name */
#define KNOWN_MOST 16
#define APART_MS 350 /* the page's clock may be so far from the phone's */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char known[KNOWN_MOST][64]; /* under lock; the oldest first */
static int known_count;
static bool ours;	 /* under lock: the sound device plays the phone */
static bool yielded; /* under lock: something else was started here; the phone has to begin anew */
static uint32_t seen;
static PhoneState state_before;

#define PROGRAMS "./airplay" /* in the pak */

bool PhoneSource_available(void) {
	static int there = -1;
	if (there < 0)
		there = Phone_available(PROGRAMS);
	return there;
}

/* ---- the phones that may */

static void read_known(void) {
	char line[256];
	FILE* f = fopen(KNOWN_FILE, "r");
	known_count = 0;
	while (f && known_count < KNOWN_MOST && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\t\n")] = '\0';
		if (line[0])
			snprintf(known[known_count++], sizeof(known[0]), "%s", line);
	}
	if (f)
		fclose(f);
}

static bool is_known(const char* id) {
	bool found = false;
	pthread_mutex_lock(&lock);
	for (int i = 0; i < known_count; i++)
		found |= strcmp(known[i], id) == 0;
	pthread_mutex_unlock(&lock);
	return found;
}

static void remember(const PhoneSnapshot* phone) {
	if (!phone->sender_id[0] || is_known(phone->sender_id))
		return;
	pthread_mutex_lock(&lock);
	if (known_count == KNOWN_MOST)
		memmove(known[0], known[1], sizeof(known[0]) * --known_count);
	snprintf(known[known_count++], sizeof(known[0]), "%s", phone->sender_id);
	pthread_mutex_unlock(&lock);
	FILE* f = fopen(KNOWN_FILE, "a");
	if (f) {
		fprintf(f, "%s\t%s\n", phone->sender_id, phone->sender);
		fclose(f);
	}
}

/* ---- the receiver */

/* "TrimUI Brick" without its maker */
static const char* own_name(void) {
	const char* name = strchr(device.says, ' ');
	return name ? name + 1 : APP_NAME;
}

void PhoneSource_follow(void) {
	static bool open;
	const bool wanted = Settings_get(SET_PHONE) && PhoneSource_available();
	if (wanted == open)
		return;
	open = wanted;
	if (!wanted) {
		if (PhoneSource_isActive(NULL))
			PlaybackService_stopActive(PlaybackService_global());
		Phone_close();
		return;
	}
	pthread_mutex_lock(&lock);
	read_known();
	pthread_mutex_unlock(&lock);
	const PhoneConfig config = {.programs = PROGRAMS, .name = own_name(), .folder = "/tmp/nx-phone", .keep = getenv("NX_PHONE_KEEP"), .known = is_known};
	open = Phone_open(&config);
}

void PhoneSource_quit(void) {
	Phone_close();
}

/* ---- as a source */

static void publish(const PhoneSnapshot* phone, PlaybackState state) {
	PlaybackService* service = PlaybackService_global();
	PlaybackSnapshot snapshot;
	memset(&snapshot, 0, sizeof(snapshot));
	snapshot.source = PLAYBACK_SOURCE_PHONE;
	snapshot.state = state;
	snapshot.display_mode = PlaybackService_isAudioOnly(service) ? PLAYBACK_DISPLAY_AUDIO_ONLY : PLAYBACK_DISPLAY_VISIBLE;
	snapshot.output_route = Output_isUsb() ? PLAYBACK_ROUTE_USB_DAC : Output_isBluetooth() ? PLAYBACK_ROUTE_BLUETOOTH
																						   : PLAYBACK_ROUTE_SPEAKER;
	snprintf(snapshot.stable_id, sizeof(snapshot.stable_id), "phone:%u", phone->song);
	snprintf(snapshot.uri, sizeof(snapshot.uri), "phone:%s - %s", phone->artist, phone->title);
	snprintf(snapshot.title, sizeof(snapshot.title), "%s", phone->title);
	snprintf(snapshot.secondary_title, sizeof(snapshot.secondary_title), "%s", phone->artist);
	snprintf(snapshot.album, sizeof(snapshot.album), "%s", phone->album);
	snprintf(snapshot.artwork_key, sizeof(snapshot.artwork_key), "%s", phone->cover_path);
	snapshot.position_ms = phone->position_ms;
	snapshot.duration_ms = phone->duration_ms;
	snapshot.source_sample_rate = snapshot.output_sample_rate = PHONE_RATE;
	snapshot.source_bits_per_sample = snapshot.output_significant_bits = 16;
	snapshot.channels = 2;
	snapshot.source_pcm_format = snapshot.output_pcm_format = PLAYBACK_PCM_S16;
	snapshot.capabilities = PLAYBACK_CAP_PLAY_PAUSE | PLAYBACK_CAP_NEXT | PLAYBACK_CAP_PREVIOUS | (phone->duration_ms > 0 ? PLAYBACK_CAP_SEEK : 0);
	PlaybackService_syncLegacy(service, PLAYBACK_SOURCE_PHONE, &snapshot);
}

static bool have_it(void) {
	pthread_mutex_lock(&lock);
	const bool is = ours;
	pthread_mutex_unlock(&lock);
	return is;
}

static void take_device(void) {
	PlaybackService* service = PlaybackService_global();
	PlaybackService_stopActive(service);
	Player_setPlaybackProfile(PLAYER_PROFILE_RADIO);
	Player_setSampleRate(PHONE_RATE);
	Player_setExternalAudioSource(Phone_pull);
	PlaybackService_setActiveSource(service, PLAYBACK_SOURCE_PHONE);
	pthread_mutex_lock(&lock);
	ours = true;
	yielded = false;
	pthread_mutex_unlock(&lock);
	Player_resumeAudio();
}

void PhoneSource_hold(void) {
	if (!have_it())
		return;
	Player_setExternalAudioSource(Phone_pull);
	PlaybackService_setActiveSource(PlaybackService_global(), PLAYBACK_SOURCE_PHONE);
	Player_resumeAudio();
	seen = 0; /* published again */
}

/* Any thread: something else begins, or the phone has gone */
static void give_device(bool to_another) {
	pthread_mutex_lock(&lock);
	const bool had = ours;
	ours = false;
	yielded |= had && to_another;
	pthread_mutex_unlock(&lock);
	if (!had)
		return;
	Player_clearExternalAudioSource(Phone_pull);
	Player_pauseAudio();
}

#define SONGS 16
static char songs[SONGS][256]; /* that have played since the phone came, in their order; the UI's thread */
static int song_count, song_at;

/* Another song: one of those beside the last one, or a new one after it */
static void follow_songs(const PhoneSnapshot* phone) {
	static char whose[64];
	if (strcmp(whose, phone->sender_id) != 0) {
		snprintf(whose, sizeof(whose), "%s", phone->sender_id);
		song_count = song_at = 0;
	}
	if (!phone->title[0] || (song_count && strcmp(songs[song_at], phone->title) == 0))
		return;
	if (song_at > 0 && strcmp(songs[song_at - 1], phone->title) == 0) {
		song_at--;
		return;
	}
	if (song_at + 1 < song_count && strcmp(songs[song_at + 1], phone->title) == 0) {
		song_at++;
		return;
	}
	if (song_count)
		song_at++;
	if (song_at == SONGS)
		memmove(songs[0], songs[1], sizeof(songs[0]) * (size_t)--song_at);
	snprintf(songs[song_at], sizeof(songs[0]), "%s", phone->title);
	song_count = song_at + 1;
}

bool PhoneSource_poll(void) {
	const uint32_t revision = Phone_revision();
	PlaybackService* service = PlaybackService_global();
	PlaybackSnapshot shown;
	PhoneSnapshot phone;
	bool begun = false;
	if (revision == seen && !have_it())
		return false;
	Phone_read(&phone);
	follow_songs(&phone); /* on any page, and in the dark: else one is missing between two */
	/* What the user has just started here is shown already, while the service is still ending the phone. */
	const bool told = PlaybackService_readSnapshot(service, &shown);
	if (have_it() && told && shown.source != PLAYBACK_SOURCE_PHONE)
		return false;
	const bool plays = phone.state == PHONE_PLAYING;
	if (!plays) {
		pthread_mutex_lock(&lock);
		yielded = false;
		pthread_mutex_unlock(&lock);
	}
	if (plays && !have_it()) {
		pthread_mutex_lock(&lock);
		const bool waits = yielded;
		pthread_mutex_unlock(&lock);
		if (!waits) {
			take_device();
			publish(&phone, PLAYBACK_STATE_PLAYING);
			begun = true;
		}
	} else if (have_it() && phone.state != PHONE_PLAYING && phone.state != PHONE_PAUSED) {
		publish(&phone, PLAYBACK_STATE_STOPPED);
		give_device(false);
		PlaybackService_setActiveSource(service, PLAYBACK_SOURCE_NONE);
	} else if (have_it()) {
		const PlaybackState state = plays ? PLAYBACK_STATE_PLAYING : PLAYBACK_STATE_PAUSED;
		if (state_before != phone.state) {
			if (plays)
				Player_resumeAudio();
			else
				Player_pauseAudio(); /* an open device costs power */
		}
		/* its place goes on by the sound device's clock; now and then that is put right */
		if (revision != seen || (told && plays && abs(shown.position_ms - phone.position_ms) > APART_MS))
			publish(&phone, state);
	}
	state_before = phone.state;
	seen = revision;
	return begun;
}

void PhoneSource_stop(void* context) {
	(void)context;
	if (have_it())
		Phone_tell(PHONE_PAUSE);
	give_device(true);
}

bool PhoneSource_isActive(void* context) {
	(void)context;
	return have_it();
}

void PhoneSource_command(const PlaybackCommand* command, void* context) {
	PlaybackSnapshot now;
	(void)context;
	switch (command->type) {
	case PLAYBACK_CMD_SEEK_ABSOLUTE:
	case PLAYBACK_CMD_SEEK_RELATIVE: /* the service has worked out where to */
		if (PlaybackService_readSnapshot(PlaybackService_global(), &now))
			Phone_seek(now.position_ms);
		break;
	case PLAYBACK_CMD_TOGGLE_PAUSE:
		Phone_tell(PHONE_TOGGLE);
		break;
	case PLAYBACK_CMD_PLAY:
		Phone_tell(PHONE_PLAY);
		break;
	case PLAYBACK_CMD_PAUSE:
		Phone_tell(PHONE_PAUSE);
		break;
	case PLAYBACK_CMD_NEXT:
		Phone_tell(PHONE_NEXT);
		break;
	case PLAYBACK_CMD_PREVIOUS:
		Phone_tell(PHONE_PREVIOUS);
		break;
	default:
		break;
	}
}

bool PhoneSource_asks(char* name, size_t size) {
	static uint32_t looked_at;
	static bool asks;
	static char who[96];
	const uint32_t revision = Phone_revision();
	if (revision != looked_at) {
		PhoneSnapshot phone;
		Phone_read(&phone);
		asks = phone.state == PHONE_ASKS;
		snprintf(who, sizeof(who), "%s", phone.sender);
		looked_at = revision;
	}
	snprintf(name, size, "%s", asks ? who : "");
	return asks;
}

void PhoneSource_answer(bool yes) {
	PhoneSnapshot phone;
	Phone_read(&phone);
	if (yes)
		remember(&phone);
	Phone_answer(yes);
}

void PhoneSource_around(char* before, char* after, size_t size) {
	static uint32_t looked_at;
	static char told[256], told_after[256]; /* which song it comes after: the list may be older or newer than the title */
	PhoneSnapshot phone;
	Phone_read(&phone);
	if (phone.upcoming != looked_at) {
		looked_at = phone.upcoming;
		told[0] = told_after[0] = '\0';
		char* list = Phone_takeUpcoming(phone.upcoming);
		const char* second = list ? strchr(list, '\n') : NULL;
		if (second && second[1]) {
			snprintf(told_after, sizeof(told_after), "%.*s", (int)strcspn(list, "\t\n"), list);
			snprintf(told, sizeof(told), "%.*s", (int)strcspn(second + 1, "\t\n"), second + 1);
		}
		free(list);
	}
	snprintf(before, size, "%s", song_at > 0 ? songs[song_at - 1] : "");
	snprintf(after, size, "%s", told[0] && strcmp(told_after, phone.title) == 0 ? told : song_at + 1 < song_count ? songs[song_at + 1]
																												  : "");
}
