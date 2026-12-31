#include "wifi_rest.h"

#include "dark.h"
#include "local_play.h"
#include "platform/platform.h"
#include "playing.h"
#include "playback/playback_service.h"
#include "settings.h"
#include "nxnet/net_file.h"
#include "nxnet/wifi_power.h"

#define IDLE_MS 20000u	/* nobody has needed it for so long. Coming back costs as much as some minutes of rest save */
#define COMES_MS 25000u /* it should have its network by then; else it is let be, as the system has it */

WifiIs WifiRest_next(WifiRest* r, const WifiSees* sees) {
	const bool needed = !sees->wanted || !sees->dark || sees->in_use || sees->soon;
	const uint32_t now = sees->now ? sees->now : 1;
	switch (r->is) {
	case WIFI_STAYS:
		if (needed || !sees->online) /* one that has no network is looking for it, and is not to be disturbed */
			r->idle_since = 0;
		else if (!r->idle_since)
			r->idle_since = now;
		else if (now - r->idle_since >= IDLE_MS)
			r->is = WIFI_RESTS;
		break;
	case WIFI_RESTS:
		if (needed) {
			r->is = WIFI_COMES;
			r->called = now;
		}
		break;
	case WIFI_COMES:
		if (sees->online || now - r->called >= COMES_MS) {
			r->is = WIFI_STAYS;
			r->idle_since = 0;
		}
		break;
	}
	return r->is;
}

static WifiRest rest;
static volatile bool wanted, there = true; /* atomic */

bool WifiRest_isThere(void) {
	return __atomic_load_n(&there, __ATOMIC_ACQUIRE);
}

void WifiRest_wanted(void) {
	__atomic_store_n(&wanted, true, __ATOMIC_RELEASE);
}

static bool is_in_use(void) {
	PlaybackSnapshot s;
	const bool elsewhere = Playing_read(&s) && s.source != PLAYBACK_SOURCE_LOCAL && s.source != PLAYBACK_SOURCE_PODCAST;
	return elsewhere || Settings_get(SET_PHONE) || WifiPower_isAsked() || NetFile_fetches();
}

void WifiRest_tick(void) {
	const WifiIs was = rest.is;
	const bool dark = Dark_is() && Playing_isOn();
	if (was == WIFI_STAYS && (!dark || !Settings_get(SET_WIFI_RESTS))) {
		rest.idle_since = 0; /* nearly always */
		return;
	}
	const bool asked = __atomic_exchange_n(&wanted, false, __ATOMIC_ACQ_REL);
	const WifiSees sees = {
		.wanted = Settings_get(SET_WIFI_RESTS) && System_can("wifi"),
		.dark = dark,
		.in_use = is_in_use(),
		.soon = asked || LocalPlay_wantsNet(),
		.online = State_isOnline(),
		.now = SDL_GetTicks(),
	};
	const WifiIs is = WifiRest_next(&rest, &sees);
	if (is == WIFI_RESTS && was != WIFI_RESTS) {
		__atomic_store_n(&there, false, __ATOMIC_RELEASE);
		WifiPower_rest();
		(void)System_tell("wifi rest", 0);
	} else if (is != WIFI_RESTS && was == WIFI_RESTS) {
		(void)System_tell("wifi back", 0);
	}
	if (is == WIFI_STAYS)
		__atomic_store_n(&there, true, __ATOMIC_RELEASE);
}
