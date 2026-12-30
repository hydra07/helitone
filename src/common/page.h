#ifndef HELITONE_PAGE_H
#define HELITONE_PAGE_H

#include <SDL2/SDL.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "awake.h"
#include "dark.h"
#include "over_page.h"
#include "pace.h"
#include "platform/platform.h"
#include "playing.h"
#include "nxui/app/ui_action_sheet.h"

/* What all pages have in common. A page is a loop, and each pass of it goes like this:
 *
 *   Keys_poll();
 *   const PageInput in = Page_input(...);	   the menu, the headset, the power button while something lies over it
 *   if (in.leave) return PAGE_QUIT;
 *   if (in.taken) {						   not for this page: whatever lies over it has had the buttons
 *	   if (in.present) UIApp_presentFrame(screen);
 *	   Page_wait(); continue;
 *   }
 *   ... its own buttons; what was chosen in its menu is in.chosen ...
 *   Page_tend(&dirty, &sign);				   the power button, sleep, the signs in the corner
 *   ... paints itself when `dirty`, and presents ...
 *   Page_wait();
 */

typedef enum {
	PAGE_BACK,	   /* to Home */
	PAGE_QUIT,	   /* the app ends */
	PAGE_TAB_LEFT, /* L1 and R1 at the first page of a section with tabs */
	PAGE_TAB_RIGHT
} PageEnd;

typedef struct PageInput {
	bool taken, leave;
	bool dirty;	  /* paint it again */
	bool present; /* something over the page was painted: present it, once */
	int chosen;	  /* in its menu; 0: nothing */
} PageInput;

/* These are answered here, wherever they stand in a menu. A page's own have lower numbers. */
enum {
	CHOICE_QUIT = 900,
	CHOICE_BUTTONS, /* what the buttons do */
	CHOICE_KEEP,	/* leave, and the music goes on */
	CHOICE_STOP,	/* leave, and it does not */
	CHOICE_TIMER,
};

/* `items`: the menu of the page as it is now, for MENU. `help`: what it is called in Over_help. A page with a player
 * turns the screen off itself; for the others it is done here while something plays. */
PageInput Page_input(SDL_Surface* screen, StatusSign* sign, HelpPage help, const MenuItem* items, int count, bool player_page);
void Page_tend(bool* dirty, StatusSign* sign);
void Page_wait(void);
bool Page_isCovered(void); /* by the menu, or by what the buttons do */

/* One more line in a menu, when there is room. `items` is an array and no pointer. */
#define Page_addChoice(items, count, label, id) Page_addChoiceOf((items), (count), (int)(sizeof(items) / sizeof((items)[0])), (label), (id))
void Page_addChoiceOf(MenuItem* items, int* count, int room, const char* label, int id);

int Page_tabStep(void);										  /* L1: -1, R1: 1 */
void Page_tickToast(char* text, uint32_t since, bool* dirty); /* it goes after a while */
char* Page_askName(const char* title, const char* now);		  /* typed on a page of its own; NULL: left. To be freed */
bool Page_goOnline(SDL_Surface* screen);					  /* false: there is no network, and a line says why */

/* ---- the app */
void Page_start(void);
void Page_finish(void);
void Page_leaveAll(void); /* the system wants it gone. Safe in a signal handler */
bool Page_isToLeave(void);

/* ---- in the dark too (Dark_wait) */
void Page_tickTimer(void);
typedef enum { NO_STATION,
			   STATION_PLAYS,
			   STATION_AWAITED } PageStation;
PageStation Page_tickWifi(void); /* it dozes when it can; not while a station is being found */

#endif
