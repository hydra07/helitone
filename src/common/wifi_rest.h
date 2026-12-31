#ifndef WIFI_REST_H
#define WIFI_REST_H

#include <stdbool.h>
#include <stdint.h>

/* The Wi-Fi without its network while the screen is off and nobody needs it: all through an album from the card, and between two times
 * that songs from the net are fetched (core/ahead.h). It is back a while before it is needed, and as soon as the screen is lit.
 * Off unless the user wants it (SET_WIFI_RESTS): whoever is logged in to the device from outside is cut off by it. */

/* What there is to go by. For a test; the app has WifiRest_tick. */
typedef struct {
	bool wanted;  /* the setting, and a device that can */
	bool dark;	  /* and music plays there */
	bool in_use;  /* a radio station, a phone, something being fetched or asked for */
	bool soon;	  /* songs are to be fetched now */
	bool online;  /* it has its network */
	uint32_t now; /* ms */
} WifiSees;

typedef enum { WIFI_STAYS, /* as the system has it */
			   WIFI_RESTS,
			   WIFI_COMES } /* it was called back, and is not there yet */ WifiIs;

typedef struct {
	WifiIs is;
	uint32_t idle_since, called; /* 0: not */
} WifiRest;

/* What it is from now on. A change is to be told to the bridge: WIFI_RESTS "wifi rest", from there to another "wifi back". */
WifiIs WifiRest_next(WifiRest* r, const WifiSees* sees);

void WifiRest_tick(void);	 /* once in every pass in the dark, and when it ends. UI thread */
bool WifiRest_isThere(void); /* false: it is asleep or on its way; asking the net would only fail. Any thread */
void WifiRest_wanted(void);	 /* somebody will need it in a moment. Any thread */

#endif
