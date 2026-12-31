#ifndef UPDATE_H
#define UPDATE_H

#include <stdbool.h>
#include <stddef.h>

#include "nxapi/release.h"

/* A newer version of the app, from its page on GitHub. Nothing of it happens by itself but that it is looked for, once a day at most, while the
 * network is there and the screen is lit. It is fetched when somebody says so, into memory; only what is different in it is
 * written, once, beside the app (".next"). launch.sh puts that in place before the app starts the next time, and takes it back when the new
 * version does not start. */

typedef enum {
	UPDATE_UNKNOWN, /* nobody has asked yet */
	UPDATE_ASKS,
	UPDATE_NO_ANSWER,
	UPDATE_NEWEST, /* this is it */
	UPDATE_THERE,  /* there is one: Update_release */
	UPDATE_COMES,  /* Update_percent */
	UPDATE_READY,  /* for the next start */
	UPDATE_BROKEN, /* it did not come whole */
	UPDATE_NO_ROOM /* or could not be written */
} UpdateState;

/* At the start: what launch.sh has done. A line about it for the user, or NULL. */
const char* Update_open(void);
void Update_close(void);
/* In every pass of a page that is seen. Once the app has run for a moment the version before it is let go. */
void Update_tick(void);

UpdateState Update_state(void);
const Release* Update_release(void);
int Update_percent(void);
/* A newer one is known of, from today or before: "0.9.2"; "" when not. For a hint; without asking anybody. */
const char* Update_known(void);

void Update_ask(void);
void Update_fetch(void); /* the one of Update_release */
void Update_stop(void);	 /* either of them; what has come stays in memory, and it goes on from there */

/* The app is to begin again, with what is ready. main() says so to launch.sh, by what it returns. */
void Update_startAgain(void);
bool Update_startsAgain(void);
#define UPDATE_START_AGAIN 75

#endif
