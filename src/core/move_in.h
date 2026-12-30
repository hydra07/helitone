#ifndef MOVE_IN_H
#define MOVE_IN_H

/* The first time: what the user has in the system's music player, or in the app that was before this one and kept its things in
 * the same folder, is copied here: stations, podcasts and how far they were heard, playlists, settings, the last song. Theirs
 * stays as it is. Films and episodes that were downloaded are not copied. Before anything else reads the app's folder. */
void MoveIn_once(void);

#endif
