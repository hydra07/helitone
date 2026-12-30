#include "online_song.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "nxapi/song_name.h"

#define PREFIX "yt:"
#define ID_LENGTH (ONLINE_SONG_ID - 1)
#define PATH_MOST 512 /* what a queue or a playlist keeps of one */

bool OnlineSong_is(const char* path) {
	return path && strncmp(path, PREFIX, sizeof(PREFIX) - 1) == 0;
}

/* No line ends or tabs in it, and no half characters where it is cut */
static size_t tidy(char* out, size_t size, const char* text) {
	size_t length = 0;
	for (; *text && length + 1 < size; text++)
		if ((unsigned char)*text >= 0x20 && *text != 0x7f)
			out[length++] = *text;
	if (*text)
		while (length > 0 && ((unsigned char)out[length] & 0xc0) == 0x80)
			length--;
	if (*text && length > 0 && (unsigned char)out[length - 1] >= 0xc0)
		length--;
	out[length] = '\0';
	return length;
}

bool OnlineSong_path(char* path, size_t size, const char* id, const char* name, const char* singer, bool sings) {
	char tidy_name[260], tidy_singer[160];
	if (!id || strlen(id) != ID_LENGTH || !name || !singer)
		return false;
	tidy(tidy_name, sizeof(tidy_name), name);
	tidy(tidy_singer, sizeof(tidy_singer), singer);
	const int length = snprintf(path, size, PREFIX "%s%s%s%s [%s]", tidy_name, tidy_singer[0] ? "\t" : "", tidy_singer[0] && !sings ? "@" : "",
								tidy_singer, id);
	return length > 0 && (size_t)length < size && length < PATH_MOST;
}

bool OnlineSong_id(const char* path, char id[ONLINE_SONG_ID]) {
	const size_t length = OnlineSong_is(path) ? strlen(path) : 0;
	if (length < sizeof(PREFIX) - 1 + ID_LENGTH + 2 || path[length - 1] != ']' || path[length - ID_LENGTH - 2] != '[')
		return false;
	const char* from = path + length - ID_LENGTH - 1;
	for (int i = 0; i < ID_LENGTH; i++)
		if (!isalnum((unsigned char)from[i]) && from[i] != '-' && from[i] != '_')
			return false;
	memcpy(id, from, ID_LENGTH);
	id[ID_LENGTH] = '\0';
	return true;
}

void OnlineSong_names(const char* path, char* name, size_t name_size, char* singer, size_t singer_size) {
	char id[ONLINE_SONG_ID];
	const char* from = OnlineSong_is(path) ? path + sizeof(PREFIX) - 1 : path;
	int length = (int)strlen(from);
	if (OnlineSong_id(path, id))
		length -= ID_LENGTH + 2;
	while (length > 0 && from[length - 1] == ' ')
		length--;
	const char* tab = memchr(from, '\t', (size_t)length);
	const int name_length = tab ? (int)(tab - from) : length;
	snprintf(name, name_size, "%.*s", name_length, from);
	const char* who = tab ? tab + 1 : "";
	int who_length = tab ? length - name_length - 1 : 0;
	if (who_length > 0 && *who == '@')
		who++, who_length--;
	if (singer)
		snprintf(singer, singer_size, "%.*s", who_length, who);
}

static bool is_channel(const char* path) {
	const char* tab = strchr(path, '\t');
	return tab && tab[1] == '@';
}

void OnlineSong_fileName(const char* path, char* name, size_t size) {
	char singer[160], title[260];
	OnlineSong_names(path, title, sizeof(title), singer, sizeof(singer));
	if (singer[0] && !is_channel(path))
		snprintf(name, size, "%s - %s", singer, title);
	else
		snprintf(name, size, "%s", title);
}

void OnlineSong_forLyrics(const char* path, char* name, size_t name_size, char* singer, size_t singer_size) {
	OnlineSong_names(path, name, name_size, singer, singer_size);
	if (is_channel(path))
		singer[0] = '\0';
	SongName_forSearch(name, singer);
}
