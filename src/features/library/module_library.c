#include "module_library.h"

#include "collection_page.h"
#include "folder_page.h"
#include "module_online.h"
#include "playlist_page.h"
#include "ui_app_theme.h"
#include "nxui/app/ui_language.h"

/* Four pages side by side, under one name at the top: L1 and R1 go from one to the next where a page has them, B leaves
 * them all. It opens on the one it was left from. */
static PageEnd (*const pages[])(SDL_Surface*) = {FolderPage_run, CollectionPage_run, PlaylistPage_run, OnlineModule_run};
static const char* const names[] = {N_("Library"), N_("Collection"), N_("Playlists"), N_("Online")};
#define PAGES (int)(sizeof(pages) / sizeof(pages[0]))

PageEnd LibraryModule_run(SDL_Surface* screen) {
	static int page;
	for (;;) {
		UIApp_setHeaderTabs(names, PAGES, page);
		const PageEnd reason = pages[page](screen);
		if (reason != PAGE_TAB_LEFT && reason != PAGE_TAB_RIGHT) {
			UIApp_clearHeaderTabs();
			return reason;
		}
		page = (page + (reason == PAGE_TAB_RIGHT ? 1 : PAGES - 1)) % PAGES;
	}
}
