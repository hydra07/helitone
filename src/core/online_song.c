#include "online_song.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "nxapi/song_name.h"

#define PREFIX "yt:"
#define CLOUD "sc:"
#define PREFIX_LENGTH 3 /* of both */
#define CLOUD_ID "sc-"	/* in front of the number, in an id */
#define NUMBER_MOST 15
#define ID_LENGTH 11  /* YouTube's */
#define PATH_MOST 512 /* what a queue or a playlist keeps of one */

bool OnlineSong_is(const char* path) {
	return path && (strncmp(path, PREFIX, PREFIX_LENGTH) == 0 || strncmp(path, CLOUD, PREFIX_LENGTH) == 0);
}

const char* OnlineSong_cloud(const char* id) {
	const char* number = strncmp(id, CLOUD_ID, sizeof(CLOUD_ID) - 1) == 0 ? id + sizeof(CLOUD_ID) - 1 : "";
	const size_t digits = strspn(number, "0123456789");
	return digits && digits <= NUMBER_MOST && !number[digits] ? number : NULL;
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

bool OnlineSong_pathWith(char* path, size_t size, const char* id, const char* name, const char* singer, bool sings, const char* picture) {
	char tidy_name[260], tidy_singer[160];
	const char* number = id ? OnlineSong_cloud(id) : NULL;
	if (!id || (!number && strlen(id) != ID_LENGTH) || !name || !singer)
		return false;
	tidy(tidy_name, sizeof(tidy_name), name);
	tidy(tidy_singer, sizeof(tidy_singer), singer);
	const bool shown = number && picture && picture[0] && !strpbrk(picture, " []\t");
	const int length = snprintf(path, size, "%s%s%s%s%s [%s%s%s]", number ? CLOUD : PREFIX, tidy_name, tidy_singer[0] ? "\t" : "", tidy_singer[0] && !sings ? "@" : "",
								tidy_singer, number ? number : id, shown ? " " : "", shown ? picture : "");
	return length > 0 && (size_t)length < size && length < PATH_MOST;
}

bool OnlineSong_path(char* path, size_t size, const char* id, const char* name, const char* singer, bool sings) {
	return OnlineSong_pathWith(path, size, id, name, singer, sings, NULL);
}

/* What stands in the brackets at its end: where it begins, and the letters up to the first blank in it. 0: there is none. */
static size_t behind(const char* path, const char** from) {
	const size_t length = OnlineSong_is(path) ? strlen(path) : 0;
	const char* open = length > PREFIX_LENGTH && path[length - 1] == ']' ? strrchr(path, '[') : NULL;
	*from = open ? open + 1 : NULL;
	return open ? strcspn(open + 1, " ]") : 0;
}

bool OnlineSong_id(const char* path, char id[ONLINE_SONG_ID]) {
	const char* from;
	const size_t length = behind(path, &from);
	if (!length)
		return false;
	if (strncmp(path, CLOUD, PREFIX_LENGTH) == 0) {
		if (length > NUMBER_MOST || strspn(from, "0123456789") != length)
			return false;
		snprintf(id, ONLINE_SONG_ID, CLOUD_ID "%.*s", (int)length, from);
		return true;
	}
	if (length != ID_LENGTH || from[length] != ']')
		return false;
	for (int i = 0; i < ID_LENGTH; i++)
		if (!isalnum((unsigned char)from[i]) && from[i] != '-' && from[i] != '_')
			return false;
	memcpy(id, from, ID_LENGTH);
	id[ID_LENGTH] = '\0';
	return true;
}

void OnlineSong_picture(const char* path, char* picture, size_t size) {
	const char* from;
	const size_t length = behind(path, &from);
	picture[0] = '\0';
	if (length && from[length] == ' ' && strncmp(path, CLOUD, PREFIX_LENGTH) == 0)
		snprintf(picture, size, "%.*s", (int)strcspn(from + length + 1, " ]"), from + length + 1);
}

void OnlineSong_names(const char* path, char* name, size_t name_size, char* singer, size_t singer_size) {
	char id[ONLINE_SONG_ID];
	const char *from = OnlineSong_is(path) ? path + PREFIX_LENGTH : path, *bracket;
	int length = (int)strlen(from);
	if (OnlineSong_id(path, id) && behind(path, &bracket))
		length = (int)(bracket - 1 - from);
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
