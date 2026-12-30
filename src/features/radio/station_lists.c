#include "station_lists.h"

#include <sys/stat.h>
#include <unistd.h>

#include "platform/platform.h"

#define KEPT_FOLDER APP_DATA "/radio/lists"
#define COUNTRIES_MOST 300
#define STATIONS_MOST 256
#define LARGEST (4 << 20)

// ------------------------------------------------------------------ the user's own

static Station own[OWN_STATIONS_MOST];
static int own_count = -1; /* not read yet */

/* Up to the next '|'; the rest of the line after it. An empty one is one as well. */
static const char* take(const char* line, char* field, size_t size) {
	const size_t length = strcspn(line, "|\r\n");
	snprintf(field, size, "%.*s", (int)length, line);
	return line + length + (line[length] == '|');
}

static void read_own(void) {
	char line[1024];
	FILE* file = fopen(OWN_STATIONS_FILE, "r");
	own_count = 0;
	while (file && own_count < OWN_STATIONS_MOST && fgets(line, sizeof(line), file)) {
		Station* s = &own[own_count];
		const char* rest = take(line, s->name, sizeof(s->name));
		rest = take(rest, s->url, sizeof(s->url));
		rest = take(rest, s->genre, sizeof(s->genre));
		(void)take(rest, s->about, sizeof(s->about));
		own_count += s->name[0] && s->url[0];
	}
	if (file) {
		fclose(file);
		return;
	}
	own_count = Stations_firstCount < OWN_STATIONS_MOST ? Stations_firstCount : OWN_STATIONS_MOST;
	memcpy(own, Stations_first, sizeof(own[0]) * (size_t)own_count);
}

static void write_own(void) {
	Folder_make(APP_DATA "/radio");
	FILE* file = fopen(OWN_STATIONS_FILE ".new", "w");
	bool fine = file != NULL;
	for (int i = 0; file && i < own_count; i++)
		fine &= fprintf(file, "%s|%s|%s|%s\n", own[i].name, own[i].url, own[i].genre, own[i].about) > 0;
	if (file)
		fine &= fclose(file) == 0;
	if (!fine || rename(OWN_STATIONS_FILE ".new", OWN_STATIONS_FILE) != 0)
		unlink(OWN_STATIONS_FILE ".new");
}

int OwnStations_all(const Station** stations) {
	if (own_count < 0)
		read_own();
	*stations = own;
	return own_count;
}

int OwnStations_find(const char* url) {
	const Station* all;
	for (int i = OwnStations_all(&all) - 1; i >= 0; i--)
		if (strcmp(all[i].url, url) == 0)
			return i;
	return -1;
}

bool OwnStations_add(const Station* station) {
	const Station* all;
	if (OwnStations_all(&all) == OWN_STATIONS_MOST)
		return false;
	own[own_count++] = *station;
	write_own();
	return true;
}

bool OwnStations_remove(const char* url) {
	const int index = OwnStations_find(url);
	if (index < 0)
		return false;
	memmove(&own[index], &own[index + 1], sizeof(own[0]) * (size_t)(--own_count - index));
	write_own();
	return true;
}

// ------------------------------------------------------------------ the world's

static bool place_of(const char* country, char* url, size_t url_size, char* file, size_t file_size) {
	char code[8];
	Stations_cleanCode(country, code, sizeof(code));
	snprintf(file, file_size, KEPT_FOLDER "/%s.json", country ? code : "countries");
	return Stations_address(country, url, url_size);
}

bool WorldStations_fetch(const char* country, bool anew, volatile bool* should_stop) {
	char url[256], file[300];
	Folder_make(KEPT_FOLDER);
	return place_of(country, url, sizeof(url), file, sizeof(file)) && Kept_fetch(url, file, anew, should_stop, NULL) == 0;
}

bool WorldStations_isHere(const char* country) {
	char url[256], file[300];
	struct stat info;
	return place_of(country, url, sizeof(url), file, sizeof(file)) && stat(file, &info) == 0 && info.st_size > 0;
}

/* To be freed; NULL */
static char* read_kept(const char* country) {
	char url[256], path[300];
	FILE* file = place_of(country, url, sizeof(url), path, sizeof(path)) ? fopen(path, "rb") : NULL;
	char* text = file ? malloc(LARGEST + 1) : NULL; /* only what is read of it becomes real memory */
	if (text)
		text[fread(text, 1, LARGEST, file)] = '\0';
	if (file)
		fclose(file);
	return text;
}

int WorldStations_countries(const StationCountry** countries) {
	static StationCountry all[COUNTRIES_MOST];
	static int count;
	char home[8] = "";
	*countries = all;
	if (count > 0)
		return count;
	char* text = read_kept(NULL);
	(void)Country_code(home, sizeof(home));
	count = text ? Stations_readCountries(text, all, COUNTRIES_MOST, home) : 0;
	free(text);
	return count > 0 ? count : 0;
}

int WorldStations_of(const char* country, const Station** stations) {
	static Station all[STATIONS_MOST];
	static int count;
	static char of[8];
	static struct timespec from; /* the file as it was read */
	char url[256], file[300];
	struct stat info = {0};
	*stations = all;
	if (!place_of(country, url, sizeof(url), file, sizeof(file)) || stat(file, &info) != 0)
		return 0;
	if (strcmp(of, country) == 0 && info.st_mtim.tv_sec == from.tv_sec && info.st_mtim.tv_nsec == from.tv_nsec)
		return count;
	char* text = read_kept(country);
	count = text ? Stations_read(text, all, STATIONS_MOST) : 0;
	count = count > 0 ? count : 0;
	free(text);
	snprintf(of, sizeof(of), "%s", country);
	from = info.st_mtim;
	return count;
}
