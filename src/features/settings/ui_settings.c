#include <stdio.h>
#include <string.h>

#include "equalizer.h"
#include "nxav/song_join.h"
#include "background.h"
#include "phone_source.h"
#include "platform/platform.h"
#include "ui_settings.h"
#include "sleep_timer.h"
#include "ui_app_theme.h"
#include "settings.h"
#include "net_cover.h"
#include "lyrics.h"
#include "spectrum.h"
#include "yt_dlp.h"
#include "ytdlp_updater.h"
#include "update.h"
#include "page.h"
#include "nxnet/job.h"
#include "nxui/app/ui_language.h"


/* How much is kept of what was fetched: counted in the background, for there may be thousands of files. */
typedef struct {
	long covers, lyrics;
} Kept;
static Kept kept = {-1, -1};
static Job* counting;
static bool count_again;

static void count_kept(void* data, volatile bool* stop) {
	Kept* k = data;
	k->covers = Folder_bytes(NET_COVERS_FOLDER, stop);
	k->lyrics = Folder_bytes(LYRICS_FOLDER, stop);
}

void UISettings_refreshCacheSizes(void) {
	Job_leave(&counting);
	count_again = Dark_is();
	Kept* k = count_again ? NULL : calloc(1, sizeof(*k));
	if (k)
		counting = Job_start(count_kept, k, free);
}

void UISettings_setAudioOnly(bool audio_only) {
	if (audio_only && counting) {
		Job_leave(&counting);
		count_again = true;
	} else if (!audio_only && count_again)
		UISettings_refreshCacheSizes();
}

bool UISettings_pollCacheSizes(void) {
	if (!counting || !Job_done(counting))
		return false;
	Kept* k = Job_take(&counting);
	if (k)
		kept = *k;
	free(k);
	return true;
}

// Format cache size as human-readable string
static void format_cache_size(long bytes, char* buf, int buf_size) {
	if (bytes < 0) {
		snprintf(buf, buf_size, "--");
	} else if (bytes >= 1024 * 1024) {
		snprintf(buf, buf_size, "%.1f MB", bytes / (1024.0 * 1024.0));
	} else if (bytes >= 1024) {
		snprintf(buf, buf_size, "%.1f KB", bytes / 1024.0);
	} else {
		snprintf(buf, buf_size, "%ld B", bytes);
	}
}

static bool is_there(SettingsItem item) {
	switch (item) {
	case SETTINGS_ITEM_USB_PORT:
		return System_can("port");
	case SETTINGS_ITEM_KEEP_PLAYING:
		return Background_available();
	case SETTINGS_ITEM_PHONE:
		return PhoneSource_available();
	case SETTINGS_ITEM_WIFI_RESTS:
		return System_can("wifi");
	default:
		return true;
	}
}

const char* const UISettings_pages[SETTINGS_PAGES] = {N_("Playback"), N_("Look"), N_("Sound"), N_("More")};

static SettingsPage page_of(SettingsItem item) {
	return item < SETTINGS_ITEM_LANGUAGE ? SETTINGS_PLAYBACK : item < SETTINGS_ITEM_EQUALIZER ? SETTINGS_LOOK
														   : item < SETTINGS_ITEM_RECEIVE	  ? SETTINGS_SOUND
																							  : SETTINGS_APP;
}

int UISettings_rows(SettingsPage page) {
	int rows = 0;
	for (int item = 0; item < SETTINGS_ITEM_COUNT; item++)
		rows += page_of(item) == page && is_there(item);
	return rows;
}

SettingsItem UISettings_itemOfRow(SettingsPage page, int row) {
	int item = 0;
	while (item < SETTINGS_ITEM_COUNT - 1 && (page_of(item) != page || !is_there(item) || row-- > 0))
		item++;
	return item;
}

static struct {
	SystemPort port;
	char device[64], timer[24];
	bool phone_failed;
	char phone[96]; /* who is there, and was let in */
} said;

static void read_said(void) {
	memset(&said, 0, sizeof(said)); /* all of it, for memcmp */
	const SystemState system = System_now();
	said.port = system.port;
	snprintf(said.device, sizeof(said.device), "%s", system.port_name);
	snprintf(said.timer, sizeof(said.timer), "%s", SleepTimer_label(SDL_GetTicks()));
	PhoneSnapshot phone;
	Phone_read(&phone);
	said.phone_failed = Settings_get(SET_PHONE) && phone.state == PHONE_FAILED;
	if (phone.state == PHONE_PLAYING || phone.state == PHONE_PAUSED)
		snprintf(said.phone, sizeof(said.phone), "%s", phone.sender);
}

bool UISettings_changed(void) {
	const typeof(said) before = said;
	read_said();
	return memcmp(&before, &said, sizeof(said)) != 0;
}

static const char* describe_port(void) {
	static char text[160];
	if (!Settings_get(SET_PORT_DAC))
		return N_("DAC: a USB DAC works in the bottom port too, while this app is open");
	switch (said.port) {
	case SYSTEM_PORT_CHARGER:
		return N_("It is charging. Unplug the charger, then plug in the DAC");
	case SYSTEM_PORT_READY:
		return N_("Ready: plug in the DAC. For charging, set this back first");
	case SYSTEM_PORT_CONNECTED:
		snprintf(text, sizeof(text), T("%s is connected"), said.device[0] ? said.device : T("The DAC"));
		return text;
	case SYSTEM_PORT_FAILED:
		return N_("The port does not switch on this system; it goes on charging");
	default:
		return N_("The bottom port is getting ready");
	}
}

static const char* describe_phone(void) {
	static char text[160];
	if (!Settings_get(SET_PHONE))
		return N_("An iPhone or a Mac on the same Wi-Fi can play here, by AirPlay, while this app is open");
	if (said.phone_failed)
		return N_("The receiver does not start. Turn this off and on again");
	if (said.phone[0]) {
		snprintf(text, sizeof(text), T("%s is connected"), said.phone);
		return text;
	}
	if (State_now().bluetooth_on)
		return N_("Bluetooth is on, and the Wi-Fi is too slow with it: turn it off for this");
	return State_now().wifi_on ? N_("On the iPhone: Control Centre, AirPlay, then the name of this device") : N_("Wi-Fi is off: turn it on in the system's settings");
}

void render_settings_menu(SDL_Surface* screen, StatusSign show_setting, SettingsPage page, int menu_selected) {
	UIApp_beginPage(screen, UISettings_pages[page], show_setting);

	char album_size[32], lyrics_size_str[32], language[64], equalizer[128];
	Equalizer_name(Equalizer_wayNow(), equalizer, sizeof(equalizer));
	format_cache_size(kept.covers, album_size, sizeof(album_size));
	format_cache_size(kept.lyrics, lyrics_size_str, sizeof(lyrics_size_str));
	const YtdlpUpdaterStatus* ytdlp = YtdlpUpdater_getStatus();

	char newer[48];
	snprintf(newer, sizeof(newer), T("%s is out"), Update_known());
	read_said();
	Spectrum_init(); /* its choices are read with the first use */
	/* Indexed by SettingsItem so the row order cannot drift from the input loop. */
	UIOption options[SETTINGS_ITEM_COUNT] = {
		[SETTINGS_ITEM_SCREEN_OFF] = {"Auto Screen Off", Settings_label(SET_SCREEN_OFF), "The screen goes dark by itself while music plays"},
		[SETTINGS_ITEM_SLEEP_TIMER] = {"Sleep Timer", said.timer, "Fades the music out after this time, then lets the device sleep"},
		[SETTINGS_ITEM_KEEP_PLAYING] = {"Keep Playing in Games", Settings_label(SET_KEEP_PLAYING), "Leave the app with START: the player of NX Redux goes on with the song or station"},
		[SETTINGS_ITEM_PHONE] = {"Music from a Phone", Settings_label(SET_PHONE), describe_phone()},
		[SETTINGS_ITEM_WIFI_RESTS] = {"Rest Wi-Fi in the Dark", Settings_label(SET_WIFI_RESTS), "Off the network while the screen is off and nothing needs it; back in time for the next songs"},
		[SETTINGS_ITEM_POWER_MODE] = {"Power Mode", Settings_label(SET_FAST), Settings_get(SET_FAST) ? "As smooth as it can be; uses more battery" : "Saves battery, and is faster by itself when there is much to do"},
		[SETTINGS_ITEM_LANGUAGE] = {"Language", UILanguage_label(language, sizeof(language)), "For all NX apps"},
		[SETTINGS_ITEM_APPEARANCE] = {"Appearance", Settings_label(SET_LIGHT), "Of the menus and lists; the player takes the colours of the cover"},
		[SETTINGS_ITEM_EFFECTS] = {"Player Effects", Settings_label(SET_EFFECTS), "How much glass and blur the player has. On High its light moves with the bass; Off saves battery"},
		[SETTINGS_ITEM_VISUALIZER_COLOR] = {"Visualizer Color", Spectrum_getColorName(), "Its shape changes with L2 on the player"},
		[SETTINGS_ITEM_REDUCED_MOTION] = {"Reduced Motion", Settings_label(SET_STILL), "Fewer things move; all else looks the same"},
		[SETTINGS_ITEM_EQUALIZER] = {"Equalizer", equalizer, Equalizer_wayNow() == EQUALIZER_SPEAKER ? "For the speaker. Headphones and Bluetooth have one of their own" : Equalizer_wayNow() == EQUALIZER_WIRE ? "For headphones and a DAC. The speaker and Bluetooth have one of their own"
																																																				: "For Bluetooth. The speaker and headphones have one of their own"},
		[SETTINGS_ITEM_LEVEL] = {"Same Loudness", Settings_label(SET_LEVEL), Settings_get(SET_LEVEL) == LEVEL_ALBUM ? "Albums as loud as each other; within one it stays as it was made" : Settings_get(SET_LEVEL) == LEVEL_SONG ? "Every song as loud as the others. One without such a tag is right from the second time on"
																																																								 : "Songs are as loud as they were made, bit for bit"},
		[SETTINGS_ITEM_EARS] = {"Headphone Image", Settings_label(SET_EARS), Settings_get(SET_EARS) == EARS_NATURAL ? "A little of each side in the other ear, as from loudspeakers: easier for long" : Settings_get(SET_EARS) == EARS_MONO ? "Both sides in both ears, for one earphone alone"
																																																											: "Left and right as they were mixed"},
		[SETTINGS_ITEM_JOIN] = {"Between Songs", Settings_label(SET_JOIN), Settings_get(SET_JOIN) == JOIN_BEAT ? "The next song comes in on the beat of this one, where both have one; else they fade" : Settings_get(SET_JOIN) == JOIN_FADE ? "This song fades while the next one comes in. Albums that go on stay whole"
																																																											 : "The next song begins right after this one"},
		[SETTINGS_ITEM_BASS_FILTER] = {"Bass Filter", Settings_label(SET_BASS_FILTER), "Takes out the deepest bass, which only makes a small speaker rattle"},
		[SETTINGS_ITEM_SOFT_LIMITER] = {"Soft Limiter", Settings_label(SET_LIMITER), "Softens the loudest peaks, so that loud songs do not crackle"},
		[SETTINGS_ITEM_SAMPLE_RATE] = {"Sample Rate", Settings_label(SET_SOURCE_RATE), "Follow source: each song is played as it was recorded, if the device can"},
		[SETTINGS_ITEM_RESAMPLER] = {"Resampler Quality", Settings_label(SET_RESAMPLER), "How finely the sound is converted; finer uses more battery. From the next song on"},
		[SETTINGS_ITEM_BUFFER] = {"Audio Buffer", Settings_label(SET_BUFFER), "More when the sound breaks up. From the next song on"},
		[SETTINGS_ITEM_USB_PORT] = {"Bottom USB-C port", Settings_label(SET_PORT_DAC), describe_port()},
		[SETTINGS_ITEM_RECEIVE] = {"Copy Songs by Wi-Fi", NULL, "From a phone or a computer, without a cable or an app: scan a code and choose", "Storage"},
		[SETTINGS_ITEM_CLEAR_CACHE] = {"Clear Album Art", album_size, "Deletes the covers that were fetched; they come again when they are needed"},
		[SETTINGS_ITEM_CLEAR_LYRICS] = {"Clear Lyrics", lyrics_size_str, "Deletes the lyrics that were fetched; they come again when they are needed"},
		[SETTINGS_ITEM_STORAGE] = {"Music and Downloads", NULL, "How much room they take, and clearing them"},
		[SETTINGS_ITEM_UPDATE] = {"Update", Update_known()[0] ? newer : APP_VERSION, "Looks for a newer version once a day. It is fetched and put in place only when you say so", "The App"},
		[SETTINGS_ITEM_YTDLP_UPDATE] = {"Update yt-dlp", YTDLP_isAvailable() ? ytdlp->version : T("Not here yet"), "Saves from YouTube what the app cannot save itself, and sometimes has to be newer"},
	};
	for (int i = 0; i < SETTINGS_ITEM_COUNT; i++)
		options[i].cycles = SettingsItem_isCycleable(i);
	const int rows = UISettings_rows(page);
	for (int row = 0; row < rows; row++)
		options[row] = options[UISettings_itemOfRow(page, row)];
	static char* change[] = {"B", "BACK", "LEFT/RIGHT", "CHANGE", NULL}; // B comes first on every page
	static char* open[] = {"B", "BACK", "A", "OPEN", NULL};
	static char* both[] = {"B", "BACK", "LEFT/RIGHT", "CHANGE", "A", "OPEN", NULL};
	static int first[SETTINGS_PAGES];
	UIApp_renderOptions(screen, options, rows, menu_selected, &first[page],
						UISettings_itemOfRow(page, menu_selected) == SETTINGS_ITEM_EQUALIZER ? both : SettingsItem_isCycleable(UISettings_itemOfRow(page, menu_selected)) ? change
																																										  : open);
}
