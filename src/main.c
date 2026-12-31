#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdbool.h>
#include <signal.h>
#include <time.h>

#include "move_in.h"
#include "platform/platform.h"
#include "lyrics.h"
#include "player.h"

// UI modules
#include "music_icons.h"
#include "ui_app_theme.h"
#include "nxapi/program.h"
#include "nxnet/http.h"
#include "nxnet/wifi_power.h"

// Module architecture
#include "page.h"
#include "name_cover.h"
#include "home_page.h"
#include "net_cover.h"
#include "collection_page.h"
#include "module_library.h"
#include "local_play.h"
#include "song_page.h"
#include "module_radio.h"
#include "radio.h"
#include "module_podcast.h"
#include "shows.h"
#include "module_search.h"
#include "module_settings.h"
#include "update.h"
#include "downloader.h"
#include "online.h"
#include "covers.h"
#include "thumbs.h"
#include "equalizer.h"
#include "settings.h"
#include "song_level.h"
#include "resume.h"
#include "background.h"
#include "module_phone.h"
#include "phone_source.h"
#include "playback/playback_service.h"
#include <SDL2/SDL_image.h>
#include "nxui/app/ui_clock.h"
#include "nxui/app/ui_effects.h"
#include "nxui/app/ui_sprites.h"
#include "nxui/app/ui_language.h"

/* Somebody wants the app to end: the user, or the system. */
static volatile sig_atomic_t quits;

static void stop_local_source(void* context) {
	(void)context;
	LocalPlay_stop();
	Awake_forPlaying(false);
}

static void stop_radio_source(void* context) {
	(void)context;
	Radio_stop();
	Awake_forPlaying(false);
}

static void stop_podcast_source(void* context) {
	(void)context;
	PodcastModule_stopForSourceSwitch();
	Awake_forPlaying(false);
}

static bool local_source_active(void* context) {
	(void)context;
	return LocalPlay_isActive();
}

static bool radio_source_active(void* context) {
	(void)context;
	PlaybackService* service = PlaybackService_global();
	PlaybackSnapshot snapshot;
	return service && PlaybackService_readSnapshot(service, &snapshot) &&
		   snapshot.source == PLAYBACK_SOURCE_RADIO &&
		   snapshot.state != PLAYBACK_STATE_STOPPED &&
		   snapshot.state != PLAYBACK_STATE_ERROR;
}

static bool podcast_source_active(void* context) {
	(void)context;
	return PodcastModule_isActive();
}

static void local_source_command(const PlaybackCommand* command, void* context) {
	(void)context;
	LocalPlay_command(command);
}

static void podcast_source_command(const PlaybackCommand* command, void* context) {
	(void)context;
	PodcastModule_controlCommand(command);
}

static void register_playback_sources(PlaybackService* service) {
	PlaybackService_registerSourceHandler(service, PLAYBACK_SOURCE_LOCAL,
										  stop_local_source, local_source_active, local_source_command, NULL);
	PlaybackService_registerSourceHandler(service, PLAYBACK_SOURCE_RADIO,
										  stop_radio_source, radio_source_active, NULL, NULL);
	PlaybackService_registerSourceHandler(service, PLAYBACK_SOURCE_PODCAST,
										  stop_podcast_source, podcast_source_active, podcast_source_command, NULL);
	PlaybackService_registerSourceHandler(service, PLAYBACK_SOURCE_PHONE,
										  PhoneSource_stop, PhoneSource_isActive, PhoneSource_command, NULL);
}

static void playback_control_maintenance_impl(bool audio_only) {
	/* This callback is deliberately split at the service boundary. Both modes
	 * still service the audible control edge (route/EOF/provider progress), but
	 * audio-only is prohibited from growing any presentation work. Keep the
	 * argument explicit so a future visible-only addition cannot be copied into
	 * the dark path accidentally. */
	(void)audio_only;
	PlaybackService* service = PlaybackService_global();
	/* Route watcher polling/reopen is a service control-plane responsibility.
	 * Visible module loops may still refresh compatibility state, but cannot
	 * independently close/reopen the shared audio device. */
	Player_processAudioRouteEvents();
	PlaybackSnapshot before;
	PlaybackSourceType source = PLAYBACK_SOURCE_NONE;
	if (service && PlaybackService_readSnapshot(service, &before))
		source = before.source;
	Player_update();
	bool natural_completion = Player_takeNaturalCompletion();
	if (source == PLAYBACK_SOURCE_NONE && service &&
		PlaybackService_readSnapshot(service, &before))
		source = before.source;
	switch (source) {
	case PLAYBACK_SOURCE_LOCAL:
		LocalPlay_tick(natural_completion);
		break;
	case PLAYBACK_SOURCE_PODCAST:
		PodcastModule_controlTick(natural_completion);
		break;
	case PLAYBACK_SOURCE_RADIO:
		Radio_tick();
		{
			PlaybackSnapshot radio_snapshot;
			if (service && PlaybackService_readSnapshot(service, &radio_snapshot) &&
				(radio_snapshot.state == PLAYBACK_STATE_STOPPED ||
				 radio_snapshot.state == PLAYBACK_STATE_ERROR))
				PlaybackService_setActiveSource(service, PLAYBACK_SOURCE_NONE);
		}
		break;
	case PLAYBACK_SOURCE_PHONE: /* PhoneSource_poll, on the page's side */
	case PLAYBACK_SOURCE_NONE:
		break;
	}
	PlaybackService_setUneventful(service, (source == PLAYBACK_SOURCE_LOCAL || source == PLAYBACK_SOURCE_PODCAST) && !Player_nearEnd());
}

static void playback_control_maintenance(void* context) {
	(void)context;
	playback_control_maintenance_impl(false);
}

static void playback_audio_only_maintenance(void* context) {
	(void)context;
	playback_control_maintenance_impl(true);
}

static void on_signal(int number) {
	(void)number;
	quits = 1;
	Page_leaveAll();
}

/* A page is left as if the app was, when a phone begins to play (common/page.c): its own is opened
 * then. False: the app is really left. */
static bool open_phone_page(SDL_Surface* screen) {
	return !quits && PhoneModule_takeWish() && PhoneModule_run(screen) != PAGE_QUIT;
}

/* The page of what plays, whatever kind of sound it is */
static PageEnd open_player(SDL_Surface* screen) {
	ResumePlace last;
	if (HomePage_stationWaits() && !PlaybackService_isPlaying(PlaybackService_global())) {
		(void)Playing_toggle();
		return RadioModule_run(screen);
	}
	if (!PlaybackService_isPlaying(PlaybackService_global())) /* where the last song was */
		return Resume_place(&last) && LocalPlay_goOn(&last) ? SongPage_run(screen) : PAGE_BACK;
	switch (PlaybackService_activeSource(PlaybackService_global())) {
	case PLAYBACK_SOURCE_LOCAL:
		return SongPage_run(screen);
	case PLAYBACK_SOURCE_RADIO:
		return RadioModule_run(screen);
	case PLAYBACK_SOURCE_PODCAST:
		return PodcastModule_run(screen, true);
	case PLAYBACK_SOURCE_PHONE:
		return PhoneModule_run(screen);
	default:
		return PAGE_BACK;
	}
}

static PageEnd open_section(SDL_Surface* screen, HomeChoice choice) {
	switch (choice) {
	case HOME_PLAYER:
		return open_player(screen);
	case HOME_LIBRARY:
		return LibraryModule_run(screen);
	case HOME_RADIO:
		return RadioModule_run(screen);
	case HOME_PODCASTS:
		return PodcastModule_run(screen, false);
	case HOME_SETTINGS:
		return SettingsModule_run(screen);
	case HOME_SEARCH:
		return SearchModule_run(screen, SEARCH_CARD);
	default:
		return PAGE_QUIT;
	}
}

/* ------------------------------------------------------------- beginning */

static bool open_screen(void) {
	char country[8] = "";
	if (!System_open(BRIDGE_PATH)) /* first: it knows the device */
		Log_error("Without the bridge: volume, sleep and the way of the sound are not known\n");
	if (!Base_open(APP_NAME))
		return false;
	Splash_show(APP_NAME);
	(void)Country_code(country, sizeof(country));
	UILanguage_init(SHARED_PATH "/nx-language", UILanguage_ofCountry(country));
	Output_open();
	NxHttp_setRoots("roots.pem"); /* beside the app, where it runs */
	NxApi_setProgram(APP_NAME " " APP_VERSION);
	MoveIn_once();
	Equalizer_open();
	Settings_open(); /* before the sound device, which is opened as it says */
	UIClock_set(UI_CLOCK_MOST);
	IMG_Init(IMG_INIT_JPG | IMG_INIT_PNG); /* before the threads that read covers do it at the same time */
	Icons_init();
	UIAppTheme_installHost();
	srand((unsigned)time(NULL)); /* for shuffle */
	return true;
}

/* The playback service runs on a thread of its own from here on: what plays goes on, whatever page is open or none. */
static bool open_sound(void) {
	PlaybackService* service;
	if (!Output_isTaken())
		Volume_mute(); /* the amplifier is silent while the device is opened, or it cracks */
	Player_setSung(Lyrics_sung);
	if (Player_init() != 0 || PlaybackService_globalInit() != 0) {
		Log_error("There is no sound\n");
		return false;
	}
	service = PlaybackService_global();
	register_playback_sources(service);
	Online_init();
	PlaybackService_setMaintenanceCallback(service, playback_control_maintenance, NULL);
	PlaybackService_setAudioOnlyMaintenanceCallback(service, playback_audio_only_maintenance, NULL);
	Player_setVolume(1.0f);
	Volume_apply();
	return true;
}

/* What the system's own player has gone on with since the app was left, or plays by itself, goes on here. */
static void take_back(SDL_Surface* screen, const BackgroundPlay* before) {
	PageEnd reason = PAGE_BACK;
	LocalPlay_setModes(before->shuffle, before->repeat);
	if (!before->song && Radio_play(before->url))
		reason = RadioModule_run(screen);
	else if (before->song && LocalPlay_goOn(&before->place))
		reason = SongPage_run(screen);
	HomePage_say(LocalPlay_takeFailure());
	if (reason == PAGE_QUIT)
		quits = 1;
}

/* ------------------------------------------------------------- and end */

/* What is to go on without the app, in *after. The system's player gets ready while this one is still heard, and the
 * page that said so is still on the panel. */
static bool hand_over(BackgroundPlay* after) {
	if (!Playing_wasLeft(after->url, sizeof(after->url)))
		return false;
	after->station = after->url[0] != '\0';
	after->song = !after->station && Resume_place(&after->place);
	LocalPlay_modes(&after->shuffle, &after->repeat);
	if (!after->song && !after->station)
		return false;
	Player_share(); /* it opens the device when it gets ready, and that lets only one in */
	return Background_prepare(after);
}

/* The service's thread comes first: it may be in the middle of a song that is stopped here. */
static void close_sound(void) {
	PlaybackService* service = PlaybackService_global();
	BackgroundPlay after = {0};
	const bool goes_on = hand_over(&after);
	UISprites_reset();
	UIEffects_touchScreen();
	Screen_clear();
	Screen_show(screen);
	PlaybackService_setMaintenanceCallback(service, NULL, NULL);
	PlaybackService_setAudioOnlyMaintenanceCallback(service, NULL, NULL);
	PlaybackService_stop(service);
	PlaybackService_stopActive(service);
	PhoneSource_quit();
	if (goes_on) {
		Player_release();
		if (after.song)
			(void)Resume_place(&after.place); /* where it has just stopped */
		(void)Background_goOn(&after);
	}
}

static void close_all(void) {
	Update_close();
	Shows_quit();
	CollectionPage_quit();
	Online_quit();
	Downloader_cleanup();
	Thumbs_quit();
	Covers_quit();
	NetCover_drop();
	Settings_close();
	Equalizer_close();
	Page_finish();
	Player_quit();
	SongLevel_close();
	PlaybackService_globalQuit(); /* the device is closed: nobody looks at it any more */
	Icons_quit();
	NameCover_release();
	Output_close();
	System_close(); /* it puts back what is not as it was: clock, light, port */
	Base_close();
}

int main(int argc, char* argv[]) {
	BackgroundPlay before;
	if (argc > 1 && strcmp(argv[1], "--tidy-up") == 0) { /* launch.sh, should the app have died */
		WifiPower_reset();								 /* it may have been kept awake. The rest nx-bridge has done */
		return 0;
	}
	if (!open_screen()) {
		Log_error("There is no screen\n");
		return EXIT_FAILURE;
	}
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);
	if (open_sound()) {
		Page_start();
		HomePage_say(Update_open());
		const bool goes_on = Background_takeBack(&before, Settings_get(SET_KEEP_PLAYING));
		Resume_open(&before.place);
		if (Settings_get(SET_PORT_DAC) && System_can("port")) {
			System_port(true);
			HomePage_say("The bottom USB-C port is for a DAC, not for charging");
		}
		if (goes_on)
			take_back(screen, &before);
		PhoneSource_follow();
		while (!quits) {
			Settings_tick();
			const HomeChoice choice = HomePage_run(screen);
			if (open_section(screen, choice) == PAGE_QUIT && !open_phone_page(screen))
				quits = 1;
			HomePage_say(LocalPlay_takeFailure());
		}
		close_sound();
	}
	const bool again = Update_startsAgain();
	close_all();
	return again ? UPDATE_START_AGAIN : EXIT_SUCCESS;
}
