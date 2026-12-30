#include "covers.h"

#include <dirent.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>

#include "nxav/audio_decoder.h"
#include "platform/platform.h"
#include "nxav/cue_sheet.h"
#include "nxav/media_tags.h"
#include "nxui/app/ui_cover.h"

#define ANSWERS 96
#define IMAGES 48				   /* those of a page with many small ones, and */
#define KEPT_MAX (6 * 1024 * 1024) /* together no more than this: a large one has half a megabyte */
#define RESULTS 4
#define FILE_MAX (8 * 1024 * 1024)
#define PIXELS_MAX (16 * 1024 * 1024)
#define MOSAIC 4
#define MOSAIC_SONGS 12

typedef struct {
	char path[512];
	int size;
	int radius;
} Query;

typedef struct {
	Query query;
	CoverInfo info;
	uint32_t used; /* 0 = free */
} Answer;

typedef struct {
	uint64_t id;
	SDL_Surface* surface;
	int size;
	uint32_t used;
} Image;

/* ---- the UI thread's cache ---- */
static Answer answers[ANSWERS];
static Image images[IMAGES];
static uint32_t cache_clock;

/* ---- shared with the worker, under `lock` ---- */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;
static pthread_t worker;
static bool worker_running, worker_quit, worker_dark;
static Query wanted, busy;
static bool has_wanted, has_busy;
static uint32_t generation;
static Answer results[RESULTS]; /* info.image is owned here until it is collected */
static int result_count;
static struct {
	uint64_t id;
	int size;
} cached[IMAGES]; /* what images[] holds, so the worker need not decode it again */

static bool same_query(const Query* a, const Query* b) {
	return a->size == b->size && a->radius == b->radius && !strcmp(a->path, b->path);
}

/* ------------------------------------------------------------ the worker */

typedef struct {
	uint8_t* bytes;
	size_t size;
	uint64_t id;
	char path[1024]; /* set when it is an image file of its own */
} Picture;

static void picture_free(Picture* picture) {
	free(picture->bytes);
	memset(picture, 0, sizeof(*picture));
}

static uint64_t hash_bytes(uint64_t hash, const uint8_t* bytes, size_t size) {
	/* every byte of a small picture, 64 KB spread over a large one */
	const size_t step = size > 65536 ? size / 65536 : 1;
	for (size_t i = 0; i < size; i += step) {
		hash ^= bytes[i];
		hash *= UINT64_C(1099511628211);
	}
	hash ^= size;
	hash *= UINT64_C(1099511628211);
	return hash ? hash : 1;
}

/* A newer question is waiting: this one is not on the screen any more. */
static bool superseded(void) {
	pthread_mutex_lock(&lock);
	const bool yes = worker_quit || worker_dark || (has_wanted && !same_query(&wanted, &busy));
	pthread_mutex_unlock(&lock);
	return yes;
}

static bool is_cached(uint64_t id, int size) {
	bool yes = false;
	pthread_mutex_lock(&lock);
	for (int i = 0; i < IMAGES; i++)
		yes = yes || (cached[i].id == id && cached[i].size == size);
	pthread_mutex_unlock(&lock);
	return yes;
}

static bool read_image_file(const char* path, Picture* picture) {
	FILE* f = fopen(path, "rb");
	if (!f)
		return false;
	bool ok = false;
	if (fseek(f, 0, SEEK_END) == 0) {
		const long size = ftell(f);
		if (size > 16 && size <= FILE_MAX && fseek(f, 0, SEEK_SET) == 0 &&
			(picture->bytes = malloc((size_t)size)) != NULL) {
			picture->size = (size_t)size;
			ok = fread(picture->bytes, 1, picture->size, f) == picture->size;
		}
	}
	fclose(f);
	if (!ok) {
		picture_free(picture);
		return false;
	}
	snprintf(picture->path, sizeof(picture->path), "%s", path);
	picture->id = hash_bytes(UINT64_C(14695981039346656037), picture->bytes, picture->size);
	return true;
}

static bool rows_are_black(const SDL_Surface* s, int from, int to) {
	for (int y = from; y < to; y += 4)
		for (int x = 0; x < s->w; x += 8) {
			const uint8_t* at = (const uint8_t*)s->pixels + (size_t)y * s->pitch + x * s->format->BytesPerPixel;
			uint32_t pixel = 0;
			uint8_t r, g, b;
			memcpy(&pixel, at, s->format->BytesPerPixel);
			SDL_GetRGB(pixel, s->format, &r, &g, &b);
			if (r > 28 || g > 28 || b > 28)
				return false;
		}
	return true;
}

/* YouTube's 4:3 pictures are a wide one between two black bars, an eighth of the height each. */
static SDL_Surface* without_bars(SDL_Surface* s) {
	const int bar = s ? s->h / 8 : 0;
	if (!s || s->w < 160 || abs(s->w * 3 - s->h * 4) > 8 || s->format->palette ||
		!rows_are_black(s, 0, bar - 3) || !rows_are_black(s, s->h - bar + 3, s->h))
		return s;
	SDL_Rect wide = {0, bar + 1, s->w, s->h - 2 * (bar + 1)};
	SDL_Surface* cut = SDL_CreateRGBSurfaceWithFormat(0, wide.w, wide.h, s->format->BitsPerPixel, s->format->format);
	if (!cut)
		return s;
	SDL_SetSurfaceBlendMode(s, SDL_BLENDMODE_NONE);
	SDL_BlitSurface(s, &wide, cut, NULL);
	SDL_FreeSurface(s);
	return cut;
}

/* Some shows hand out pictures of 3000 pixels, which take more than a second to read, every time the app is opened. Those in
 * its own folders are kept in a size that is enough; a picture that is the user's stays as it is. */
#define KEPT_MOST 1200
#define KEPT_SIDE 800

static SDL_Surface* keep_smaller(const char* path, SDL_Surface* s) {
	int (*save)(SDL_Surface*, const char*, int); /* not every system's SDL_image has it; all can write the other kind */
	char other[sizeof(((Picture*)0)->path) + 8];
	const bool ours = strncmp(path, APP_DATA "/", sizeof(APP_DATA)) == 0 || strncmp(path, CARD_PATH "/.cache/", sizeof(CARD_PATH "/.cache/") - 1) == 0;
	if (!s || !ours || (s->w <= KEPT_MOST && s->h <= KEPT_MOST))
		return s;
	s = UICover_downscaleMax(s, KEPT_SIDE);
	*(void**)&save = dlsym(RTLD_DEFAULT, "IMG_SaveJPG");
	snprintf(other, sizeof(other), "%s.new", path);
	if ((save ? save(s, other, 90) : IMG_SavePNG(s, other)) != 0 || !Picture_isTooLarge(other, 1) || rename(other, path) != 0)
		(void)unlink(other);
	return s;
}

static SDL_Surface* decode(const Picture* picture) {
	int w = 0, h = 0;
	FILE* f = fmemopen(picture->bytes, picture->size, "rb");
	if (f) {
		(void)Picture_sizeOfFile(f, &w, &h);
		fclose(f);
	}
	if ((int64_t)w * h > PIXELS_MAX)
		return NULL;
	if (picture->path[0] && picture->size > 12 && !memcmp(picture->bytes + 8, "WEBP", 4))
		return without_bars(Picture_load(picture->path));
	SDL_RWops* rw = SDL_RWFromConstMem(picture->bytes, (int)picture->size);
	return rw ? keep_smaller(picture->path, without_bars(IMG_Load_RW(rw, 1))) : NULL;
}

/* 0 is the best name for a folder's image, -1 is not an image. */
static int image_rank(const char* name) {
	static const char* const kinds[] = {".jpg", ".jpeg", ".png", ".webp"};
	static const char* const names[] = {"cover", "folder", "front", "album", "albumart", "artwork"};
	const char* dot = strrchr(name, '.');
	bool image = false;
	for (size_t i = 0; dot && i < sizeof(kinds) / sizeof(kinds[0]); i++)
		image = image || !strcasecmp(dot, kinds[i]);
	if (!image)
		return -1;
	const size_t stem = (size_t)(dot - name);
	const int count = (int)(sizeof(names) / sizeof(names[0]));
	for (int i = 0; i < count; i++)
		if (strlen(names[i]) == stem && !strncasecmp(name, names[i], stem))
			return i;
	return count;
}

static void keep_first(char* first, size_t size, const char* name) {
	if (!first[0] || strcasecmp(name, first) < 0)
		snprintf(first, size, "%s", name);
}

static bool join(char* out, size_t size, const char* folder, const char* name) {
	const int n = snprintf(out, size, "%s/%s", folder, name);
	return n > 0 && (size_t)n < size;
}

static bool song_picture(const char* path, Picture* picture, CoverInfo* info) {
	MediaTags tags;
	if (!MediaTags_read(path, MEDIA_TAGS_PICTURE, &tags))
		return false;
	if (info) {
		snprintf(info->title, sizeof(info->title), "%s", tags.title);
		snprintf(info->artist, sizeof(info->artist), "%s", tags.artist);
	}
	if (!tags.picture)
		return false;
	picture->bytes = tags.picture;
	picture->size = tags.picture_size;
	picture->path[0] = '\0';
	picture->id = hash_bytes(UINT64_C(14695981039346656037), picture->bytes, picture->size);
	return true;
}

/* `info` takes the counts; NULL for a folder that is only searched. `songs` false:
 * an image file or nothing. */
static bool folder_picture(const char* folder, Picture* picture, CoverInfo* info, bool songs, int depth) {
	DIR* dir = opendir(folder);
	if (!dir)
		return false;
	char image[256] = "", song[256] = "", next[256] = "", path[1024];
	int rank = -1;
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		const char* name = entry->d_name;
		if (name[0] == '.')
			continue;
		bool is_folder = entry->d_type == DT_DIR;
		if (entry->d_type == DT_UNKNOWN || entry->d_type == DT_LNK) {
			struct stat st;
			is_folder = join(path, sizeof(path), folder, name) && stat(path, &st) == 0 &&
						S_ISDIR(st.st_mode);
		}
		if (is_folder) {
			if (info)
				info->folders++;
			keep_first(next, sizeof(next), name);
			continue;
		}
		const int r = image_rank(name);
		if (r >= 0) {
			if (rank < 0 || r < rank) {
				rank = r;
				image[0] = '\0';
			}
			if (r == rank)
				keep_first(image, sizeof(image), name);
		} else if (songs && AudioDecoder_detectFormat(name) != AUDIO_FORMAT_UNKNOWN) {
			if (info)
				info->songs++;
			keep_first(song, sizeof(song), name);
		}
	}
	closedir(dir);
	if (superseded())
		return false;
	if (image[0] && join(path, sizeof(path), folder, image) && read_image_file(path, picture))
		return true;
	if (!songs)
		return false;
	if (song[0])
		return join(path, sizeof(path), folder, song) && song_picture(path, picture, NULL);
	return next[0] && depth < 2 && join(path, sizeof(path), folder, next) &&
		   folder_picture(path, picture, NULL, true, depth + 1);
}

/* A song's own picture, else its folder's image file. */
static bool any_song_picture(const char* path, Picture* picture, CoverInfo* info) {
	if (song_picture(path, picture, info))
		return true;
	char folder[1024], room[1024];
	snprintf(folder, sizeof(folder), "%s", CueSheet_onCard(path, room, sizeof(room)));
	char* slash = strrchr(folder, '/');
	if (!slash || slash == folder)
		return false;
	*slash = '\0';
	return folder_picture(folder, picture, NULL, false, 0);
}

static int playlist_pictures(const char* playlist, Picture out[MOSAIC]) {
	FILE* f = fopen(playlist, "r");
	if (!f)
		return 0;
	char line[1024], path[1024];
	int count = 0, songs = 0;
	while (count < MOSAIC && songs < MOSAIC_SONGS && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = '\0';
		if (!line[0] || line[0] == '#')
			continue;
		if (line[0] == '/') {
			snprintf(path, sizeof(path), "%s", line);
		} else {
			const char* slash = strrchr(playlist, '/');
			const int n = slash ? snprintf(path, sizeof(path), "%.*s/%s", (int)(slash - playlist),
										   playlist, line)
								: -1;
			if (n < 0 || n >= (int)sizeof(path))
				continue;
		}
		songs++;
		if (superseded())
			break;
		Picture picture = {0};
		if (!any_song_picture(path, &picture, NULL))
			continue;
		bool seen = false;
		for (int i = 0; i < count; i++)
			seen = seen || out[i].id == picture.id;
		if (seen)
			picture_free(&picture);
		else
			out[count++] = picture;
	}
	fclose(f);
	return count;
}

static SDL_Surface* mosaic(const Picture pictures[MOSAIC], int size, int radius) {
	SDL_Surface* whole = SDL_CreateRGBSurfaceWithFormat(0, size, size, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!whole)
		return NULL;
	const int half = size / 2;
	for (int i = 0; i < MOSAIC && !superseded(); i++) {
		SDL_Surface* source = decode(&pictures[i]);
		if (!source)
			continue;
		const SDL_Rect crop = UICover_squareCrop(source);
		SDL_Rect to = {i % 2 ? half : 0, i / 2 ? half : 0, i % 2 ? size - half : half,
					   i / 2 ? size - half : half};
		SDL_Surface* part = UICover_scale(source, &crop, to.w, to.h);
		SDL_FreeSurface(source);
		if (part) {
			SDL_SetSurfaceBlendMode(part, SDL_BLENDMODE_NONE);
			SDL_BlitSurface(part, NULL, whole, &to);
			SDL_FreeSurface(part);
		}
	}
	UICover_maskRounded(whole, radius);
	return whole;
}

/* False when the search was cut short: there is no answer to keep. */
static bool look(const Query* query, CoverInfo* info) {
	Picture pictures[MOSAIC] = {{0}};
	int count = 0;
	struct stat st;
	const char* dot = strrchr(query->path, '.');
	char room[1024];
	if (stat(CueSheet_onCard(query->path, room, sizeof(room)), &st) != 0)
		return !superseded();
	if (S_ISDIR(st.st_mode))
		count = folder_picture(query->path, &pictures[0], info, true, 0) ? 1 : 0;
	else if (dot && !strncasecmp(dot, ".m3u", 4))
		count = playlist_pictures(query->path, pictures);
	else if (image_rank(query->path) >= 0)
		count = read_image_file(query->path, &pictures[0]) ? 1 : 0;
	else
		count = any_song_picture(query->path, &pictures[0], info) ? 1 : 0;

	bool done = !superseded();
	if (done && count > 0) {
		uint64_t id = pictures[0].id;
		if (count == MOSAIC)
			for (int i = 1; i < MOSAIC; i++)
				id = (id ^ pictures[i].id) * UINT64_C(1099511628211);
		/* corners belong to the picture kept in the cache */
		id ^= (uint64_t)query->radius << 48;
		info->image_id = id ? id : 1;
		if (!is_cached(info->image_id, query->size)) {
			if (count == MOSAIC) {
				info->image = mosaic(pictures, query->size, query->radius);
			} else {
				SDL_Surface* source = decode(&pictures[0]);
				if (source) {
					info->image = UICover_rounded(source, query->size, query->radius);
					SDL_FreeSurface(source);
				}
			}
			if (info->image)
				SDL_SetSurfaceBlendMode(info->image, SDL_BLENDMODE_BLEND);
			else
				info->image_id = 0; /* a file no decoder reads */
		}
		done = !superseded();
	}
	for (int i = 0; i < MOSAIC; i++)
		picture_free(&pictures[i]);
	if (!done && info->image) {
		SDL_FreeSurface(info->image);
		info->image = NULL;
	}
	return done;
}

static void* worker_main(void* unused) {
	(void)unused;
	setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 10); /* playback reads the same card */
	pthread_mutex_lock(&lock);
	while (!worker_quit) {
		if (!has_wanted || worker_dark) {
			pthread_cond_wait(&wake, &lock);
			continue;
		}
		busy = wanted;
		has_wanted = false;
		has_busy = true;
		const uint32_t started = generation;
		const Query query = busy;
		pthread_mutex_unlock(&lock);

		Answer answer = {.query = query};
		const bool done = look(&query, &answer.info);

		pthread_mutex_lock(&lock);
		has_busy = false;
		if (!done)
			continue;
		if (has_wanted && same_query(&wanted, &query))
			has_wanted = false;		 /* the list went away and came back */
		if (started != generation) { /* Covers_forget while it was looking */
			if (answer.info.image)
				SDL_FreeSurface(answer.info.image);
			continue;
		}
		if (result_count == RESULTS) {
			if (results[0].info.image)
				SDL_FreeSurface(results[0].info.image);
			memmove(&results[0], &results[1], sizeof(results[0]) * (RESULTS - 1));
			result_count--;
		}
		results[result_count++] = answer;
	}
	pthread_mutex_unlock(&lock);
	return NULL;
}

/* --------------------------------------------------------- the UI thread */

static Image* find_image(uint64_t id, int size) {
	for (int i = 0; i < IMAGES; i++)
		if (images[i].surface && images[i].id == id && images[i].size == size)
			return &images[i];
	return NULL;
}

static void ask(const Query* query) {
	pthread_mutex_lock(&lock);
	bool known = (has_wanted && same_query(&wanted, query)) ||
				 (!has_wanted && has_busy && same_query(&busy, query));
	for (int i = 0; i < result_count; i++) /* about to be collected */
		known = known || same_query(&results[i].query, query);
	if (!known) {
		wanted = *query;
		has_wanted = true;
		if (!worker_running) {
			worker_quit = false;
			worker_running = pthread_create(&worker, NULL, worker_main, NULL) == 0;
		}
		pthread_cond_signal(&wake);
	}
	pthread_mutex_unlock(&lock);
}

static bool make_query(Query* query, const char* path, int size, int radius) {
	memset(query, 0, sizeof(*query));
	if (!path || !path[0] || size <= 0 || strlen(path) >= sizeof(query->path))
		return false;
	strcpy(query->path, path);
	query->size = size;
	query->radius = radius;
	return true;
}

static const CoverInfo* find_answer(const Query* query) {
	for (int i = 0; i < ANSWERS; i++) {
		Answer* a = &answers[i];
		if (!a->used || !same_query(&a->query, query))
			continue;
		a->info.image = NULL;
		if (a->info.image_id) {
			Image* image = find_image(a->info.image_id, query->size);
			if (!image)
				break; /* dropped since: decode it again */
			image->used = ++cache_clock;
			a->info.image = image->surface;
		}
		a->used = ++cache_clock;
		return &a->info;
	}
	return NULL;
}

const CoverInfo* Covers_look(const char* path, int size, int radius) {
	Query query;
	if (!make_query(&query, path, size, radius))
		return NULL;
	const CoverInfo* info = find_answer(&query);
	if (!info)
		ask(&query);
	return info;
}

const CoverInfo* Covers_known(const char* path, int size, int radius) {
	Query query;
	return make_query(&query, path, size, radius) ? find_answer(&query) : NULL;
}

bool Covers_names(const char* path, char* title, size_t title_size, char* artist, size_t artist_size) {
	for (int i = 0; path && i < ANSWERS; i++) {
		if (!answers[i].used || strcmp(answers[i].query.path, path) != 0)
			continue;
		if (!answers[i].info.title[0]) /* no tags, or no such file any more */
			return false;
		snprintf(title, title_size, "%s", answers[i].info.title);
		snprintf(artist, artist_size, "%s", answers[i].info.artist);
		return true;
	}
	return false;
}

static void drop_image(Image* image) {
	SDL_FreeSurface(image->surface);
	memset(image, 0, sizeof(*image));
	cached[image - images].id = 0;
}

/* The pictures asked for last stay, as many as fit. */
static void make_room(const Image* keep) {
	for (;;) {
		size_t bytes = 0;
		Image* oldest = NULL;
		for (int i = 0; i < IMAGES; i++) {
			Image* image = &images[i];
			if (!image->surface)
				continue;
			bytes += (size_t)image->surface->pitch * (size_t)image->surface->h;
			if (image != keep && (!oldest || image->used < oldest->used))
				oldest = image;
		}
		if (bytes <= KEPT_MAX || !oldest)
			return;
		drop_image(oldest);
	}
}

/* Free slots have never been used, so they are the oldest. */
static Image* oldest_image(void) {
	Image* oldest = &images[0];
	for (int i = 1; i < IMAGES; i++)
		if (images[i].used < oldest->used)
			oldest = &images[i];
	return oldest;
}

static void store(Answer* result) {
	if (result->info.image) {
		Image* slot = find_image(result->info.image_id, result->query.size);
		if (!slot)
			slot = oldest_image();
		if (slot->surface)
			SDL_FreeSurface(slot->surface);
		*slot = (Image){result->info.image_id, result->info.image, result->query.size, ++cache_clock};
		cached[slot - images].id = slot->id;
		cached[slot - images].size = slot->size;
		result->info.image = NULL;
		make_room(slot);
	}
	Answer* slot = &answers[0];
	for (int i = 0; i < ANSWERS; i++) {
		if (answers[i].used && same_query(&answers[i].query, &result->query)) {
			slot = &answers[i];
			break;
		}
		if (answers[i].used < slot->used)
			slot = &answers[i];
	}
	*slot = *result;
	slot->used = ++cache_clock;
}

bool Covers_poll(void) {
	pthread_mutex_lock(&lock);
	const int count = result_count;
	for (int i = 0; i < count; i++)
		store(&results[i]);
	result_count = 0;
	pthread_mutex_unlock(&lock);
	return count > 0;
}

void Covers_forget(void) {
	pthread_mutex_lock(&lock);
	generation++;
	has_wanted = false;
	for (int i = 0; i < result_count; i++)
		if (results[i].info.image)
			SDL_FreeSurface(results[i].info.image);
	result_count = 0;
	for (int i = 0; i < IMAGES; i++) {
		if (images[i].surface)
			SDL_FreeSurface(images[i].surface);
		cached[i].id = 0;
	}
	memset(images, 0, sizeof(images));
	memset(answers, 0, sizeof(answers));
	pthread_mutex_unlock(&lock);
}

void Covers_forgetFile(const char* path) {
	pthread_mutex_lock(&lock);
	generation++; /* what is being looked at may be from before */
	for (int i = result_count - 1; i >= 0; i--)
		if (strcmp(results[i].query.path, path) == 0) {
			if (results[i].info.image)
				SDL_FreeSurface(results[i].info.image);
			memmove(&results[i], &results[i + 1], sizeof(results[0]) * (size_t)(result_count - i - 1));
			result_count--;
		}
	for (int i = 0; i < ANSWERS; i++)
		if (answers[i].used && strcmp(answers[i].query.path, path) == 0)
			memset(&answers[i], 0, sizeof(answers[i]));
	pthread_mutex_unlock(&lock);
}

void Covers_setAudioOnly(bool audio_only) {
	pthread_mutex_lock(&lock);
	worker_dark = audio_only;
	if (audio_only)
		has_wanted = false; /* the page asks again when it is drawn */
	pthread_cond_signal(&wake);
	pthread_mutex_unlock(&lock);
}

void Covers_quit(void) {
	pthread_mutex_lock(&lock);
	const bool running = worker_running;
	worker_quit = true;
	worker_running = false;
	pthread_cond_signal(&wake);
	pthread_mutex_unlock(&lock);
	if (running)
		pthread_join(worker, NULL);
	Covers_forget();
}
