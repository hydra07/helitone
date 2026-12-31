#include <stdio.h>
#include <string.h>
#include "platform/platform.h"
#include "background.h"
#include "settings.h"
#include "over_page.h"
#include "nxui/app/ui_action_sheet.h"
#include "nxui/app/ui_effects.h"
#include "nxui/app/ui_language.h"
#include "nxui/app/ui_shell.h"
#include "nxui/app/ui_sprites.h"

/* What the buttons of the player pages do (MENU; on the pages with a menu of their own
 * "Playback Controls" there). */
#define LEAVE_HELP {"START" /* the last: only with its setting on */, N_("Leave the app, the sound goes on")}
#define SCREEN_OFF_HELP                                      \
	{"SELECT|POWER", N_("Screen off, the sound goes on")}, { \
		"B", N_("Back, the sound goes on")                   \
	}

static const UIKeyHelp music_help[] = {
	{"A", "Play or pause"},
	{"L1|R1", "Previous or next song"},
	{"LEFT|RIGHT", "10 s back or on, held for more"},
	{"UP|DOWN", "Other song, or line of lyrics"},
	{"R2|F2", "Cover or lyrics"},
	{"L2|F1", "Another shape of the timeline, or of the lyrics"},
	{"X", "Shuffle"},
	{"Y", "Repeat"},
	SCREEN_OFF_HELP,
	LEAVE_HELP};
static const UIKeyHelp radio_help[] = {
	{"A", "Stop or start"},
	{"UP|R1", "Next station"},
	{"DOWN|L1", "Previous station"},
	{"L2|F1", "Another shape of the timeline"},
	SCREEN_OFF_HELP,
	LEAVE_HELP};
static const UIKeyHelp phone_help[] = {
	{"A", "Play or pause"},
	{"L1|R1", "Previous or next song"},
	{"LEFT|RIGHT", "10 s back or on, held for more"},
	{"UP|DOWN", "Other song, or line of lyrics"},
	{"R2|F2", "Cover or lyrics"},
	{"L2|F1", "Another shape of the timeline"},
	SCREEN_OFF_HELP};
static const UIKeyHelp podcast_help[] = {
	{"A", "Play or pause"},
	{"LEFT|RIGHT", "15 s back or 30 s on, held for more"},
	{"UP|DOWN", "Faster or slower"},
	{"R2|F2", "Cover or captions"},
	{"L2|F1", "Another shape of the timeline"},
	SCREEN_OFF_HELP};

#define KEYS(help) help, (int)(sizeof(help) / sizeof(help[0]))
#define HELP_MOST 16

/* Few devices have F1 and F2. */
static void show_keys(SDL_Surface* screen, const char* title, const UIKeyHelp* help, int count) {
	static char buttons[HELP_MOST][24];
	UIKeyHelp own[HELP_MOST];
	const bool has_them = Keys_has(KEYS_FN1);
	for (int i = 0; i < count && i < HELP_MOST; i++) {
		snprintf(buttons[i], sizeof(buttons[i]), "%s", help[i].key);
		if (!has_them && strstr(buttons[i], "|F"))
			*strstr(buttons[i], "|F") = '\0';
		own[i] = (UIKeyHelp){buttons[i], help[i].action};
	}
	UIDialog_showKeys(screen, title, own, SDL_min(count, HELP_MOST));
}

void Over_help(SDL_Surface* screen, HelpPage page) {
	const int without = Settings_get(SET_KEEP_PLAYING) && Background_available() ? 0 : 1;
	switch (page) {
	case HELP_MUSIC:
		show_keys(screen, "Music player", KEYS(music_help) - without);
		break;
	case HELP_RADIO:
		show_keys(screen, "Radio", KEYS(radio_help) - without);
		break;
	case HELP_PHONE:
		show_keys(screen, "Music from a phone", KEYS(phone_help));
		break;
	case HELP_PODCAST:
		show_keys(screen, "Podcast player", KEYS(podcast_help));
		break;
	default:
		break;
	}
}

/* Two lines in the middle of a black screen. */
static void on_black(SDL_Surface* screen, const char* what, const char* how) {
	const char* const lines[2] = {what, how};
	TTF_Font* const fonts[2] = {font.large, font.small};
	const int gap = DP(4);
	int y = (screen->h - TTF_FontHeight(fonts[0]) - gap - TTF_FontHeight(fonts[1])) / 2;
	UISprites_cover();
	UIEffects_leaveRoom();
	SDL_FillRect(screen, NULL, 0xFF000000);
	for (int i = 0; i < 2; i++) {
		SDL_Surface* line = Text_render(fonts[i], lines[i], i ? (SDL_Color){153, 153, 153, 255} : (SDL_Color){255, 255, 255, 255});
		if (line)
			SDL_BlitSurface(line, NULL, screen, &(SDL_Rect){(screen->w - line->w) / 2, y});
		SDL_FreeSurface(line);
		y += TTF_FontHeight(fonts[i]) + gap;
	}
}

void Over_goesDark(SDL_Surface* screen) {
	char how[96];
	snprintf(how, sizeof(how), T("Press POWER or SELECT + %s to wake"), Keys_label("A"));
	on_black(screen, T("The music goes on"), how);
}

void Over_goesToSleep(SDL_Surface* screen) {
	on_black(screen, T("The device goes to sleep"), T("Press POWER to wake it"));
}
