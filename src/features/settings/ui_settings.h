#ifndef __UI_SETTINGS_H__
#define __UI_SETTINGS_H__

#include "platform/platform.h"
#include <SDL2/SDL.h>
#include <stdbool.h>

// Settings menu rows: one definition shared by the renderer and the input loop.
typedef enum {
	SETTINGS_ITEM_SCREEN_OFF = 0,
	SETTINGS_ITEM_SLEEP_TIMER,
	SETTINGS_ITEM_KEEP_PLAYING, /* only where Background_available() */
	SETTINGS_ITEM_PHONE,		/* only where PhoneSource_available() */
	SETTINGS_ITEM_WIFI_RESTS,	/* only where somebody can tell the Wi-Fi to */
	SETTINGS_ITEM_POWER_MODE,
	SETTINGS_ITEM_LANGUAGE,
	SETTINGS_ITEM_APPEARANCE,
	SETTINGS_ITEM_EFFECTS,
	SETTINGS_ITEM_VISUALIZER_COLOR,
	SETTINGS_ITEM_REDUCED_MOTION,
	SETTINGS_ITEM_EQUALIZER,
	SETTINGS_ITEM_LEVEL,
	SETTINGS_ITEM_EARS,
	SETTINGS_ITEM_JOIN,
	SETTINGS_ITEM_BASS_FILTER,
	SETTINGS_ITEM_SOFT_LIMITER,
	SETTINGS_ITEM_SAMPLE_RATE,
	SETTINGS_ITEM_RESAMPLER,
	SETTINGS_ITEM_BUFFER,
	SETTINGS_ITEM_USB_PORT, /* only where the device has such a port */
	SETTINGS_ITEM_RECEIVE,
	SETTINGS_ITEM_CLEAR_CACHE,
	SETTINGS_ITEM_CLEAR_LYRICS,
	SETTINGS_ITEM_STORAGE,
	SETTINGS_ITEM_UPDATE,
	SETTINGS_ITEM_YTDLP_UPDATE,
	SETTINGS_ITEM_COUNT
} SettingsItem;

/* Rows whose value changes in place with LEFT/RIGHT (and A). Toggles are
 * two-value cycles, so the D-pad works the same on every value row. */
static inline bool SettingsItem_isCycleable(int item) {
	return item >= SETTINGS_ITEM_SCREEN_OFF && item <= SETTINGS_ITEM_USB_PORT;
}
/* Four pages side by side; L1 and R1 go from one to the next. */
typedef enum { SETTINGS_PLAYBACK,
			   SETTINGS_LOOK,
			   SETTINGS_SOUND,
			   SETTINGS_APP, /* what it keeps, and its versions */
			   SETTINGS_PAGES } SettingsPage;
extern const char* const UISettings_pages[SETTINGS_PAGES];
/* The rows of a page that are there on this device: how many, and which item a row is. */
int UISettings_rows(SettingsPage page);
SettingsItem UISettings_itemOfRow(SettingsPage page, int row);
/* True when a row says something else than when it was drawn: the port, the sleep timer. */
bool UISettings_changed(void);
void UISettings_refreshCacheSizes(void);
void UISettings_setAudioOnly(bool audio_only);
bool UISettings_pollCacheSizes(void);

// Render the settings menu
// menu_selected: the row of that page
void render_settings_menu(SDL_Surface* screen, StatusSign show_setting, SettingsPage page, int menu_selected);

#endif
