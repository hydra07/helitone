#ifndef HELITONE_TYPING_PAGE_H
#define HELITONE_TYPING_PAGE_H

#include <SDL2/SDL.h>
#include <stdbool.h>

/* What is offered for the words so far, under them */
typedef struct {
	/* The lines, the best first, and how many. It does not wait, and they are there until it is asked again. */
	int (*lines)(const char* words, const char** lines, int most);
	bool (*changed)(void);	  /* in every pass: there are other lines now for the same words. Or NULL */
	unsigned (*things)(void); /* a bit for each of the last lines that is a song itself, 1 for the first. Or NULL: none is */
} TypingOffers;
extern const TypingOffers TypingPage_youtube; /* YouTube's, which come a moment later */

typedef struct {
	const char* title;
	const char* words;			/* to go on with, or NULL */
	const char* keep;			/* the app's file with what was looked for before, which is offered too */
	const TypingOffers* offers; /* or NULL */
	bool music;					/* songs of YouTube Music come as well (nxapi/suggest.h) */
} TypingWish;
/* Words to look for. NULL: it was left; else the caller frees them. UITyping_taken says which line it was. */
char* TypingPage_run(SDL_Surface* screen, const TypingWish* wish);

/* The same for a name, which has capitals and signs as well. `now`: the one it has, or NULL. */
char* TypingPage_name(SDL_Surface* screen, const char* title, const char* now);

#endif
