#ifndef STATION_LISTS_H
#define STATION_LISTS_H

#include <stdbool.h>

#include "nxapi/stations.h"

/* The user's own stations: a file on the card that can be written with a computer too, a line for each: name, address,
 * genre and what it says of itself, with '|' between them. For the UI's thread. */
#define OWN_STATIONS_FILE APP_DATA "/radio/stations.txt"
#define OWN_STATIONS_MOST 32

int OwnStations_all(const Station** stations); /* how many */
int OwnStations_find(const char* url);		   /* which one it is; -1: none of them */
bool OwnStations_add(const Station* station);  /* false: there is no room */
bool OwnStations_remove(const char* url);

/* Those of the world, by country (nxapi/stations.h). What was asked for once stays on the card, and is asked for again
 * after a day if there is a net. `country` NULL: the countries themselves. */
bool WorldStations_fetch(const char* country, bool anew, volatile bool* should_stop); /* waits for the net; any thread */
bool WorldStations_isHere(const char* country);
/* Read from the card, on the UI's thread; valid until the next call. How many */
int WorldStations_countries(const StationCountry** countries); /* the user's own one first */
int WorldStations_of(const char* country, const Station** stations);

#endif
