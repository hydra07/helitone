#include "platform.h"

#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "nxav/old_text.h"
#include "nxnet/http.h"

#define FRESH_S 86400
#define LIST_MOST (8 << 20)

void Folder_make(const char* path) {
	char whole[600];
	snprintf(whole, sizeof(whole), "%s", path);
	for (char* slash = strchr(whole + 1, '/'); slash; slash = strchr(slash + 1, '/')) {
		*slash = '\0';
		(void)mkdir(whole, 0755);
		*slash = '/';
	}
	(void)mkdir(whole, 0755);
}

/* What stands in it, one after the other, until `each` says false */
static bool for_each_file(const char* path, bool (*each)(const char* file, void* data), void* data) {
	char file[700];
	bool goes_on = true;
	DIR* all = opendir(path);
	for (struct dirent* e; all && goes_on && (e = readdir(all));)
		if (e->d_name[0] != '.' && snprintf(file, sizeof(file), "%s/%s", path, e->d_name) < (int)sizeof(file))
			goes_on = each(file, data);
	if (all)
		closedir(all);
	return goes_on;
}

typedef struct {
	long bytes;
	volatile bool* stop;
} Weight;

static bool weigh(const char* file, void* data) {
	Weight* w = data;
	struct stat info;
	w->bytes += stat(file, &info) == 0 ? (long)info.st_size : 0;
	return !(w->stop && __atomic_load_n(w->stop, __ATOMIC_ACQUIRE));
}

long Folder_bytes(const char* path, volatile bool* stop) {
	Weight w = {.stop = stop};
	return for_each_file(path, weigh, &w) ? w.bytes : -1;
}

static bool throw_away(const char* file, void* unused) {
	(void)unused;
	(void)unlink(file);
	return true;
}

void Folder_empty(const char* path) {
	(void)for_each_file(path, throw_away, NULL);
}

char* File_read(const char* path, size_t most) {
	struct stat info;
	if (stat(path, &info) != 0 || info.st_size < 1 || (size_t)info.st_size > most)
		return NULL;
	FILE* file = fopen(path, "rb");
	char* text = file ? malloc((size_t)info.st_size + 1) : NULL;
	const size_t got = text ? fread(text, 1, (size_t)info.st_size, file) : 0;
	if (file)
		fclose(file);
	if (!got) {
		free(text);
		return NULL;
	}
	text[got] = '\0';
	return OldText_whole(text, got);
}

static const char* beside(const char* path, char* other, size_t size) {
	snprintf(other, size, "%s.new", path);
	return other;
}

FILE* File_begin(const char* path) {
	char other[700];
	return fopen(beside(path, other, sizeof(other)), "wb");
}

bool File_end(FILE* file, const char* path, bool to_keep) {
	char other[700];
	(void)beside(path, other, sizeof(other));
	if (!file)
		return false;
	bool fine = fflush(file) == 0 && !ferror(file) && (!to_keep || fdatasync(fileno(file)) == 0);
	fine &= fclose(file) == 0;
	fine = fine && rename(other, path) == 0;
	if (!fine)
		(void)unlink(other);
	return fine;
}

bool File_write(const char* path, const char* text) {
	FILE* file = File_begin(path);
	if (file)
		(void)fputs(text, file);
	return File_end(file, path, false);
}

bool File_fetch(const char* url, const char* path, volatile bool* should_stop) {
	size_t size = 0;
	char* bytes = NxHttp_fetch(url, &(NxHttpRequest){.timeout_ms = 15000, .should_stop = should_stop}, LIST_MOST, &size, NULL);
	FILE* file = bytes && size ? File_begin(path) : NULL;
	if (file)
		(void)fwrite(bytes, 1, size, file);
	free(bytes);
	return File_end(file, path, false);
}

/* Names of files on the card are made with it: it has to stay as it is. */
unsigned Small_hash(const char* text) {
	unsigned sum = 5381;
	while (*text)
		sum = sum * 33 + (unsigned char)*text++;
	return sum;
}

void Small_time(char* out, size_t size, int seconds) {
	const int hours = seconds / 3600, minutes = seconds / 60 % 60;
	hours ? snprintf(out, size, "%d:%02d:%02d", hours, minutes, seconds % 60) : snprintf(out, size, "%d:%02d", minutes, seconds % 60);
}

int Kept_fetch(const char* url, const char* path, bool force, volatile bool* should_stop, volatile int* progress) {
	struct stat info;
	const bool there = stat(path, &info) == 0 && info.st_size > 0;
	if (there && !force && time(NULL) - info.st_mtime < FRESH_S)
		return 0;
	if (progress)
		*progress = 0;
	const bool kept = File_fetch(url, path, should_stop);
	if (progress)
		*progress = 100;
	return kept || there ? 0 : -1;
}

/* Where most people are who have such a device; the system's own table has the rest, if it has one */
static const char* const zones[][2] = {
	{"Asia/Ho_Chi_Minh", "VN"}, {"Asia/Saigon", "VN"}, {"Asia/Shanghai", "CN"}, {"Asia/Hong_Kong", "HK"}, {"Asia/Taipei", "TW"}, {"Asia/Tokyo", "JP"}, {"Asia/Seoul", "KR"}, {"Asia/Bangkok", "TH"}, {"Asia/Jakarta", "ID"}, {"Asia/Manila", "PH"}, {"Asia/Kuala_Lumpur", "MY"}, {"Asia/Singapore", "SG"}, {"Asia/Kolkata", "IN"}, {"Asia/Calcutta", "IN"}, {"Asia/Dubai", "AE"}, {"Asia/Riyadh", "SA"}, {"Asia/Jerusalem", "IL"}, {"Europe/London", "GB"}, {"Europe/Paris", "FR"}, {"Europe/Berlin", "DE"}, {"Europe/Madrid", "ES"}, {"Europe/Rome", "IT"}, {"Europe/Lisbon", "PT"}, {"Europe/Amsterdam", "NL"}, {"Europe/Brussels", "BE"}, {"Europe/Vienna", "AT"}, {"Europe/Zurich", "CH"}, {"Europe/Warsaw", "PL"}, {"Europe/Prague", "CZ"}, {"Europe/Stockholm", "SE"}, {"Europe/Oslo", "NO"}, {"Europe/Copenhagen", "DK"}, {"Europe/Helsinki", "FI"}, {"Europe/Moscow", "RU"}, {"Europe/Kiev", "UA"}, {"Europe/Istanbul", "TR"}, {"Europe/Athens", "GR"}, {"Europe/Budapest", "HU"}, {"Europe/Bucharest", "RO"}, {"Europe/Dublin", "IE"}, {"America/New_York", "US"}, {"America/Chicago", "US"}, {"America/Denver", "US"}, {"America/Phoenix", "US"}, {"America/Los_Angeles", "US"}, {"America/Toronto", "CA"}, {"America/Vancouver", "CA"}, {"America/Mexico_City", "MX"}, {"America/Sao_Paulo", "BR"}, {"America/Buenos_Aires", "AR"}, {"America/Santiago", "CL"}, {"America/Bogota", "CO"}, {"America/Lima", "PE"}, {"Australia/Sydney", "AU"}, {"Australia/Melbourne", "AU"}, {"Australia/Brisbane", "AU"}, {"Australia/Perth", "AU"}, {"Pacific/Auckland", "NZ"}, {"Africa/Cairo", "EG"}, {"Africa/Johannesburg", "ZA"}, {"Africa/Lagos", "NG"}};

bool Country_code(char* code, size_t size) {
	static const char* const links[] = {"/tmp/localtime", "/etc/localtime"};
	char place[300] = "";
	const char* zone = getenv("TZ");
	for (int i = 0; i < 2 && (!zone || !strchr(zone, '/')); i++) {
		const ssize_t n = readlink(links[i], place, sizeof(place) - 1);
		if (n > 0) {
			place[n] = '\0';
			const char* from = strstr(place, "zoneinfo/");
			zone = from ? from + 9 : NULL;
		}
	}
	if (!zone)
		return false;
	for (size_t i = 0; i < sizeof(zones) / sizeof(zones[0]); i++)
		if (strcmp(zone, zones[i][0]) == 0) {
			snprintf(code, size, "%s", zones[i][1]);
			return true;
		}
	char line[300], two[4], name[128];
	FILE* table = fopen("/usr/share/zoneinfo/zone.tab", "r");
	bool found = false;
	while (table && !found && fgets(line, sizeof(line), table))
		if (line[0] != '#' && sscanf(line, "%3s %*s %127s", two, name) == 2 && strcmp(name, zone) == 0) {
			snprintf(code, size, "%s", two);
			found = true;
		}
	if (table)
		fclose(table);
	return found;
}

/* The name alone in the middle; NULL: nothing */
void Splash_show(const char* name) {
	Screen_clear();
	SDL_Surface* words = name ? Text_render(font.title, name, (SDL_Color){236, 237, 242, 255}) : NULL;
	if (words)
		SDL_BlitSurface(words, NULL, screen, &(SDL_Rect){(screen->w - words->w) / 2, (screen->h - words->h) / 2, 0, 0});
	SDL_FreeSurface(words);
	Gpu_clear();
	Screen_show(screen);
}
