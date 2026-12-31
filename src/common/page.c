#include "page.h"

#include <signal.h>
#include <string.h>

#include "module_phone.h"
#include "news.h"
#include "phone_source.h"
#include "player.h"
#include "equalizer.h"
#include "settings.h"
#include "sleep_timer.h"
#include "wifi_rest.h"
#include "timer_panel.h"
#include "typing_page.h"
#include "ui_player.h"
#include "update.h"
#include "youtube_podcast.h"
#include "nxnet/wifi_power.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_sprites.h"

#define WIFI_LOOK_MS 90
#define CLOSE_HELP (KEYS_A | KEYS_B | KEYS_X | KEYS_Y | KEYS_UP | KEYS_DOWN | KEYS_LEFT | KEYS_RIGHT | KEYS_L1 | KEYS_R1 | KEYS_START | KEYS_SELECT)

static SDL_Surface* seen;
static volatile sig_atomic_t to_leave;

void Page_leaveAll(void) {
	to_leave = 1;
}

bool Page_isToLeave(void) {
	return to_leave;
}

/* On a player's page its own line says it, where nothing lies under it. */
static void tell(SDL_Surface* screen, const char* text) {
	if (!PlayerUI_tell(text))
		UIKit_notice(screen, text);
}

// ------------------------------------------------------------------ what the buttons do, over a page

static struct {
	bool open, painted;
} help_sheet;

bool Page_isCovered(void) {
	return help_sheet.open || UIActionSheet_isOpen();
}

static void open_help(bool open) {
	help_sheet.open = open;
	help_sheet.painted = false;
}

// ------------------------------------------------------------------ menus

void Page_addChoiceOf(MenuItem* items, int* count, int room, const char* label, int id) {
	if (*count >= room || *count >= MENU_ITEMS_MOST)
		return;
	MenuItem* item = &items[(*count)++];
	snprintf(item->label, sizeof(item->label), "%s", label);
	item->id = id;
}

/* The page's own, and the timer while something plays: one step up from the first line in a player's menu, where one
 * looks for it in the dark, and before "Quit App" in the others. */
static void open_menu(SDL_Surface* screen, const MenuItem* items, int count, bool player_page) {
	MenuItem all[MENU_ITEMS_MOST];
	char timer[MENU_TEXT_MOST];
	int n = 0, before = count;
	for (int i = 0; i < count && !player_page; i++)
		if (items[i].id == CHOICE_QUIT)
			before = i;
	if (count >= MENU_ITEMS_MOST || !Playing_isOn())
		before = -1;
	snprintf(timer, sizeof(timer), "%s", T("Sleep Timer"));
	if (SleepTimer_isOn())
		snprintf(timer, sizeof(timer), "%s" UIKit_META_SEP "%s", T("Sleep Timer"), T(SleepTimer_label(SDL_GetTicks())));
	for (int i = 0; i <= count; i++) {
		if (i == before)
			Page_addChoice(all, &n, timer, CHOICE_TIMER);
		if (i < count && n < MENU_ITEMS_MOST)
			all[n++] = items[i];
	}
	UIActionSheet_open(all, n);
	UIActionSheet_render(screen);
	UISprites_present();
}

static void choose(SDL_Surface* screen, int id, PageInput* in) {
	switch (id) {
	case CHOICE_QUIT:
		in->leave = Playing_mayLeave(screen);
		break;
	case CHOICE_KEEP:
		(void)Playing_leave(screen, false); /* and if it ended meanwhile, it is left anyway */ /* fall through */
	case CHOICE_STOP:
		in->leave = true;
		break;
	case CHOICE_TIMER:
		TimerPanel_open(screen);
		break;
	case CHOICE_BUTTONS:
		open_help(true);
		break;
	default:
		in->chosen = id;
		break;
	}
	in->dirty = true;
}

// ------------------------------------------------------------------ one pass

/* What Page_tend does for a page does not come to it while something lies over it. */
static void tend_under(PageInput* in, StatusSign* sign) {
	Awake_tick(seen, &in->dirty);
	*sign = Status_sign();
	if (Awake_powerTapped()) { /* the page has to run to turn the screen off */
		UIActionSheet_close();
		open_help(false);
		in->dirty = true;
	}
	in->taken = true;
}

/* The buttons of a headset */
static void take_media_keys(PageInput* in) {
	for (MediaKey key; (key = Keys_media()) != MEDIA_NONE;) {
		const bool done = key == MEDIA_PLAY ? Playing_toggle() : key == MEDIA_NEXT ? Playing_skip(1)
																				   : key == MEDIA_PREVIOUS && Playing_skip(-1);
		in->dirty |= done;
		in->taken |= done;
	}
}

/* A phone that was never let in wants to play. It is asked about over any page, until somebody answers. */
static bool ask_about_phone(SDL_Surface* screen, StatusSign* sign, PageInput* in) {
	static bool shown;
	char who[96], question[160];
	if (Page_isCovered())
		return false;
	if (!PhoneSource_asks(who, sizeof(who))) {
		in->dirty |= shown;
		return shown = false;
	}
	if (Keys_wentDown(KEYS_A | KEYS_B)) {
		PhoneSource_answer(Keys_wentDown(KEYS_A));
		shown = false;
		return in->dirty = in->taken = true;
	}
	tend_under(in, sign);
	if (!shown || in->dirty) {
		snprintf(question, sizeof(question), T("%s wants to play here"), who);
		UIDialog_ask(screen, question, "After a yes it may always do so", N_("ALLOW"));
		in->present = shown = true;
	}
	return true;
}

static void run_timer_panel(SDL_Surface* screen, PageInput* in) {
	const char* says = NULL;
	TimerPanel_handleInput(&says);
	if (says) {
		tell(screen, says);
		in->dirty = true;
	}
}

static void run_menu(SDL_Surface* screen, PageInput* in) {
	const MenuResult result = UIActionSheet_handleInput();
	if (result.action == MENU_RESULT_SELECTED)
		choose(screen, result.id, in);
	else if (result.action == MENU_RESULT_CANCEL || Keys_repeats(KEYS_UP | KEYS_DOWN))
		UISprites_present(); /* it moves over the page, which stays as it is */
}

PageInput Page_input(SDL_Surface* screen, StatusSign* sign, HelpPage help, const MenuItem* items, int count, bool player_page) {
	PageInput in = {0};
	char text[256];
	seen = screen;
	if (!Dark_is()) {
		if (to_leave) {
			in.leave = true;
			return in;
		}
		if (Awake_note(text, sizeof(text)))
			tell(screen, text);
		if (Keys_anyDown())
			Pace_button();
		YTP_update(); /* films are saved on whatever page is open */
	}
	take_media_keys(&in);
	if (PhoneSource_poll())
		PhoneModule_wish();
	if (Dark_overPage(screen, player_page, &in))
		return in;
	if (!Dark_is()) {
		if (ask_about_phone(screen, sign, &in))
			return in;
		if (help != HELP_PHONE && PhoneModule_wishes()) {
			in.leave = true; /* main() opens its page then */
			return in;
		}
		if (Keys_anyDown())
			Dark_touched();
		if (News_take(SDL_GetTicks(), text, sizeof(text)))
			tell(screen, text);
	}

	/* what a button leads to may take a while: that it was felt is seen before */
	if (Keys_wentDown(KEYS_A) && !Dark_is() && !help_sheet.open && !TimerPanel_isOpen())
		UIApp_press();

	/* also while something lies over the page: or the press that closed it would open the menu */
	const bool menu = Keys_tapped(KEYS_MENU, SDL_GetTicks());
	if (TimerPanel_isOpen()) {
		run_timer_panel(screen, &in);
	} else if (UIActionSheet_isOpen()) {
		run_menu(screen, &in);
	} else if (menu && !help_sheet.open && count > 0) {
		open_menu(screen, items, count, player_page);
	} else if (menu) {
		open_help(!help_sheet.open && help == HELP_MUSIC); /* a player without a menu */
		in.dirty = true;
	} else if (help_sheet.open) {
		if (Keys_wentDown(CLOSE_HELP)) {
			open_help(false);
			in.dirty = true;
		}
	} else {
		if (player_page && Keys_tappedStart(SDL_GetTicks()))
			in.leave = Playing_leave(screen, true);
		return in; /* the page goes on, and calls Page_tend itself */
	}
	tend_under(&in, sign);
	if (help_sheet.open && (in.dirty || !help_sheet.painted)) {
		Over_help(screen, help);
		help_sheet.painted = in.present = true;
	}
	return in;
}

void Page_tend(bool* dirty, StatusSign* sign) {
	Settings_tick();
	Equalizer_tick();
	(void)Page_tickWifi();
	if (Dark_is())
		return; /* Dark_wait looks after it there */
	Awake_tick(seen, dirty);
	Update_tick();
	*dirty |= Status_changed();
	*sign = Status_sign();
}

void Page_wait(void) {
	if (Dark_is()) {
		Dark_wait();
		return;
	}
	Page_tickTimer();
	UISprites_tick();
	Pace_frame();
}

// ------------------------------------------------------------------ small things

int Page_tabStep(void) {
	return Keys_wentDown(KEYS_L1) ? -1 : Keys_wentDown(KEYS_R1) ? 1
																: 0;
}

void Page_tickToast(char* text, uint32_t since, bool* dirty) {
	if (text[0] && SDL_GetTicks() - since >= TOAST_DURATION) {
		text[0] = '\0';
		*dirty = true;
	}
}

char* Page_askName(const char* title, const char* now) {
	return TypingPage_name(seen, title, now);
}

bool Page_goOnline(SDL_Surface* screen) {
	const bool online = State_isOnline();
	if (!online)
		UIKit_notice(screen, State_now().wifi_on ? "Wi-Fi is not connected" : "Wi-Fi is off: turn it on in the system's settings");
	return online;
}

// ------------------------------------------------------------------ in the dark too

void Page_tickTimer(void) {
	float part;
	if (!SleepTimer_isOn())
		return;
	switch (SleepTimer_tick(SDL_GetTicks(), Playing_isOn(), &part)) {
	case SLEEP_TIMER_VOLUME:
		Player_setVolume(part);
		break;
	case SLEEP_TIMER_PAUSE:
		Playing_rest();
		break;
	case SLEEP_TIMER_SLEEP:
		Awake_soon();
		break;
	case SLEEP_TIMER_NOTHING:
		break;
	}
}

PageStation Page_tickWifi(void) {
	static uint32_t looked;
	static PageStation is;
	const uint32_t now = SDL_GetTicks();
	PlaybackSnapshot s;
	if (now - looked < WIFI_LOOK_MS)
		return is;
	looked = now;
	const bool waited = is == STATION_AWAITED;
	if (!Playing_read(&s) || s.source != PLAYBACK_SOURCE_RADIO)
		is = NO_STATION;
	else
		is = s.state == PLAYBACK_STATE_LOADING || s.state == PLAYBACK_STATE_BUFFERING ? STATION_AWAITED : STATION_PLAYS;
	if (waited != (is == STATION_AWAITED))
		WifiPower_hurry(!waited);
	WifiPower_tick();
	WifiRest_tick();
	return is;
}

// ------------------------------------------------------------------ the app

void Page_start(void) {
	Dark_callOff();
	Dark_touched();
	Pace_start();
}

void Page_finish(void) {
	WifiPower_rest();
	Dark_end();
	Dark_light(); /* there is no next frame that would bring it */
	Pace_finish();
	Awake_letGo();
	UISprites_reset();
}
