#include "module_storage.h"

#include <stdbool.h>
#include <stdio.h>

#include "platform/platform.h"
#include "page.h"
#include "storage.h"
#include "ui_app_theme.h"
#include "nxui/app/ui_action_sheet.h"
#include "nxui/app/ui_kit.h"
#include "nxui/app/ui_language.h"

static void render_storage(SDL_Surface* screen, int selected) {
	UIOption options[STORAGE_COUNT] = {0};
	char sizes[STORAGE_COUNT][40];
	static int first;
	UIApp_beginPage(screen, "Storage", Status_sign());
	for (int i = 0; i < STORAGE_COUNT; i++) {
		Storage_formatSize(Storage_cachedSize((StorageCategory)i), sizes[i], sizeof(sizes[i]));
		options[i].label = Storage_name((StorageCategory)i);
		options[i].value = sizes[i];
	}
	UIApp_renderOptions(screen, options, STORAGE_COUNT, selected, &first,
						(char*[]){"B", "BACK", "A", "CLEAR", NULL});
}

PageEnd StorageModule_run(SDL_Surface* screen) {
	int selected = 0;
	bool confirm = false, dirty = true;
	StatusSign show_setting = STATUS_NONE;
	Storage_refreshSizes();
	while (1) {
		Keys_poll();
		PageInput global = Page_input(screen, &show_setting, 0, NULL, 0, false);
		if (global.leave)
			return PAGE_QUIT;
		if (global.taken) {
			if (global.dirty)
				dirty = true;
			if (global.present)
				UIApp_presentFrame(screen);
			Page_wait();
			continue;
		}
		if (confirm) {
			if (Keys_wentDown(KEYS_A)) {
				Storage_clear((StorageCategory)selected);
				Storage_refreshSizes();
				confirm = false;
				dirty = true;
			} else if (Keys_wentDown(KEYS_B)) {
				confirm = false;
				dirty = true;
			}
		} else if (Keys_walk(&selected, STORAGE_COUNT))
			dirty = true;
		else if (Keys_wentDown(KEYS_A)) {
			confirm = true;
			dirty = true;
		} else if (Keys_wentDown(KEYS_B))
			return PAGE_BACK;
		Page_tend(&dirty, &show_setting);
		if (Storage_pollSizes())
			dirty = true;
		if (UIApp_pageTransitionNeedsRender())
			dirty = true;
		if (dirty) {
			render_storage(screen, selected);
			if (confirm) {
				char text[160];
				snprintf(text, sizeof(text), T("Delete all of it: %s?"), T(Storage_name((StorageCategory)selected)));
				UIDialog_ask(screen, text, "This cannot be undone", N_("DELETE"));
			}
			UIApp_presentFrame(screen);
			dirty = false;
			Page_wait();
		} else
			Page_wait();
	}
}
