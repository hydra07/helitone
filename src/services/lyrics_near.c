#include "lyrics_near.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "folder.h"

#define NAME_MOST 256
static const char* const folders[] = {"", "/lyrics", "/Lyrics", "/lrc", "/LRC", "/歌词"};

static bool is_words(const char* name) {
	const char* ending = strrchr(name, '.');
	return ending && strcasecmp(ending, ".lrc") == 0;
}

size_t LyricsNear_key(const char* name, char* out, size_t size) {
	static const char* const signs[] = {"（", "）", "【", "】", "《", "》", "－", "—", "–", "、", "，", "・", "·", "　", "’", "‘", "“", "”"};
	size_t n = 0;
	int depth = 0;
	const char* from = name;
	/* "01 ", "01. ", "1-02 - ": but a song may be called 1999, so letters have to follow */
	const char* p = name + strspn(name, "0123456789-. _");
	if (p > name && p - name <= 8 && isdigit((unsigned char)name[0]) && *p && !isspace((unsigned char)*p) && strpbrk(name, "-. _") < p && strpbrk(name, "-. _"))
		from = p;
	for (p = from; *p && n + 4 < size;) {
		size_t skip = 0;
		for (size_t i = 0; i < sizeof(signs) / sizeof(signs[0]) && !skip; i++)
			if (strncmp(p, signs[i], strlen(signs[i])) == 0) {
				skip = strlen(signs[i]);
				depth += i == 0 || i == 2 ? 1 : (i == 1 || i == 3) && depth ? -1
																			: 0;
			}
		if (skip) {
			p += skip;
			continue;
		}
		const unsigned char c = (unsigned char)*p++;
		if (c == '(' || c == '[')
			depth++;
		else if ((c == ')' || c == ']') && depth)
			depth--;
		else if (!depth && (c >= 0x80 || isalnum(c)))
			out[n++] = (char)tolower(c);
	}
	out[n] = '\0';
	return n;
}

/* How well a file is called like the song: by title and singer, or by the title alone. */
static int fits(const char* file, const char* both, const char* turned, const char* title) {
	char name[NAME_MOST], key[NAME_MOST];
	snprintf(name, sizeof(name), "%.*s", (int)(strrchr(file, '.') - file), file);
	if (!LyricsNear_key(name, key, sizeof(key)))
		return 0;
	if (strcmp(key, both) == 0 || strcmp(key, turned) == 0)
		return 80;
	return strcmp(key, title) == 0 ? 60 : 0;
}

static int add(LyricsNear* files, int count, int most, const char* path, int how) {
	int at = count;
	while (at > 0 && files[at - 1].fits < how)
		at--;
	if (at >= most)
		return count;
	count = count < most ? count + 1 : most;
	memmove(&files[at + 1], &files[at], sizeof(files[0]) * (size_t)(count - at - 1));
	snprintf(files[at].path, sizeof(files[at].path), "%s", path);
	files[at].fits = how;
	return count;
}

int LyricsNear_find(const char* song, const char* artist, const char* title, LyricsNear* files, int most) {
	static const char* const endings[] = {".lrc", ".LRC", ".Lrc"};
	char above[512], path[600], both[NAME_MOST * 2], turned[NAME_MOST * 2], key[NAME_MOST], words[NAME_MOST * 2];
	const char *name = Folder_nameOf(song), *ending = strrchr(name, '.');
	const int length = ending ? (int)(ending - name) : (int)strlen(name);
	int count = 0;
	Folder_above(song, above, sizeof(above));
	for (size_t f = 0; f < sizeof(folders) / sizeof(folders[0]) && !count; f++)
		for (size_t e = 0; e < sizeof(endings) / sizeof(endings[0]) && !count; e++)
			if (snprintf(path, sizeof(path), "%s%s/%.*s%s", above, folders[f], length, name, endings[e]) < (int)sizeof(path) && access(path, R_OK) == 0)
				count = add(files, count, most, path, 100);
	if (count || LyricsNear_key(title, key, sizeof(key)) < 2)
		return count;
	snprintf(words, sizeof(words), "%s %s", artist, title);
	(void)LyricsNear_key(words, both, sizeof(both));
	snprintf(words, sizeof(words), "%s %s", title, artist);
	(void)LyricsNear_key(words, turned, sizeof(turned));
	struct stat last = {0};
	for (size_t f = 0; f < sizeof(folders) / sizeof(folders[0]); f++) {
		struct stat now;
		snprintf(path, sizeof(path), "%s%s", above, folders[f]);
		if (stat(path, &now) != 0 || (f && now.st_ino == last.st_ino && now.st_dev == last.st_dev))
			continue; /* on most cards the case makes no difference: the same one again */
		last = now;
		DIR* all = opendir(path);
		for (struct dirent* e; all && (e = readdir(all));) {
			const int how = e->d_name[0] != '.' && is_words(e->d_name) ? fits(e->d_name, both, turned, key) : 0;
			if (how && snprintf(words, sizeof(words), "%s/%s", path, e->d_name) < (int)sizeof(words))
				count = add(files, count, most, words, how - (int)f);
		}
		if (all)
			closedir(all);
	}
	return count;
}
