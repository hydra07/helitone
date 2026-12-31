#include "ask.h"

#include "page.h"
#include "nxui/app/ui_action_sheet.h"
#include "nxui/app/ui_shell.h"

bool Ask_sure(SDL_Surface* screen, const char* title, const char* text, const char* yes) {
	StatusSign sign = STATUS_NONE;
	bool shown = false, dark = false;
	while (1) {
		bool dirty = !shown;
		Keys_poll();
		const PageInput global = Page_input(screen, &sign, 0, NULL, 0, false);
		if (global.leave) /* the page before is told the same */
			return false;
		if (dark && !Dark_is()) /* nobody has answered before the screen went off, and the page under the question is gone: it is a no, and that page comes back */
			return false;
		dark = Dark_is();
		dirty |= global.dirty;
		if (!global.taken) {
			if (shown && (Keys_wentDown(KEYS_A) || Keys_wentDown(KEYS_B)))
				return Keys_wentDown(KEYS_A);
			Page_tend(&dirty, &sign);
			if (dirty && !Dark_is())
				UIDialog_ask(screen, title, text, yes);
		}
		if (global.present || (dirty && !global.taken && !Dark_is())) {
			UIApp_presentFrame(screen);
			shown = !global.taken;
		}
		Page_wait();
	}
}
