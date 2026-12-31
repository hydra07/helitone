#include "save_song.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "platform/platform.h"
#include "captions.h"
#include "nxav/m4a_save.h"
#include "nxnet/http.h"
#include "nxnet/net_save.h"
#include "nxapi/soundcloud.h"
#include "nxapi/youtube_choices.h"
#include "online.h"
#include "online_song.h"

#define PICTURE_MOST (2 << 20)
#define LONG (24 << 20)	  /* so much is not fetched twice because the screen went off */
#define WRITE (512 << 10) /* few large pieces are what a card likes best */

typedef struct {
	const SaveSong* job;
	FILE* file; /* out of memory, or from the card */
	NetReader* net;
	int64_t size, at;
	bool counts;
} Source;

static bool stopped(const SaveSong* job) {
	return job->should_stop && __atomic_load_n(job->should_stop, __ATOMIC_ACQUIRE);
}

static int read_source(void* from, void* buffer, size_t size) {
	Source* s = from;
	if (stopped(s->job))
		return -1;
	int got = s->net ? NetReader_read(s->net, buffer, size) : (int)fread(buffer, 1, size, s->file);
	if (s->file && got <= 0 && ferror(s->file))
		got = -1;
	s->at += got > 0 ? got : 0;
	if (s->counts && s->size > 0 && s->job->percent)
		__atomic_store_n(s->job->percent, (int)(s->at < s->size ? s->at * 100 / s->size : 100), __ATOMIC_RELAXED);
	return got;
}

static uint8_t* picture_at(const SaveSong* job, const char* url, size_t* size) {
	uint8_t* picture = (uint8_t*)NxHttp_fetch(url, &(NxHttpRequest){.should_stop = job->should_stop}, PICTURE_MOST, size, NULL);
	if (picture && (*size < 4 || picture[0] != 0xff || picture[1] != 0xd8)) {
		free(picture);
		picture = NULL;
	}
	return picture;
}

/* The largest one that is there: 1280 x 720, or what every film has */
static uint8_t* picture_of(const SaveSong* job, size_t* size) {
	uint8_t* picture = NULL;
	char url[160];
	for (int i = 0; !picture && !stopped(job) && Yt_pictureAt(job->id, YT_PICTURE_LARGE, i, url, sizeof(url)); i++)
		picture = picture_at(job, url, size);
	return picture;
}

/* A long one is brought to the card as it is first, where it can wait. */
static bool open_source(Source* s, const YtStream* sound, const char* raw) {
	s->file = Online_openWhole(s->job->id);
	if (s->file && fseeko(s->file, 0, SEEK_END) == 0) {
		s->size = ftello(s->file);
		rewind(s->file);
		if (sound->size <= 0 || s->size == sound->size)
			return true;
	}
	if (s->file)
		fclose(s->file);
	s->file = NULL;
	s->size = sound->size;
	s->counts = sound->size < LONG;
	if (s->counts) {
		s->net = NetReader_open(sound->url, 0, s->job->should_stop);
		return s->net != NULL;
	}
	if (access(raw, F_OK) != 0 && NetSave_file(sound->url, raw, s->job->percent, NULL, NULL, s->job->should_stop) < 0)
		return false;
	s->file = fopen(raw, "rb");
	return s->file != NULL;
}

/* From where it is read to the card, with what it is called and its picture */
static bool write_song(Source* source, const M4aNames* names) {
	const char* path = source->job->path;
	FILE* out = fopen(path, "wb");
	char* room = out ? malloc(WRITE) : NULL;
	if (room)
		setvbuf(out, room, _IOFBF, WRITE);
	bool fine = out && M4aSave(read_source, source, out, names);
	if (out && fclose(out) != 0)
		fine = false;
	if (!fine)
		unlink(path);
	free(room);
	return fine;
}

/* As SoundCloud has it, which is in parts */
static bool write_parts(const SaveSong* job, const char* name, const char* singer, uint8_t* cover, size_t size) {
	Source source = {.job = job, .counts = true, .file = Online_openToKeep(job->id, job->should_stop)};
	if (!source.file)
		return false;
	source.size = Online_sizeOfId(job->id);
	const bool fine = write_song(&source, &(M4aNames){name, singer, cover, size});
	fclose(source.file);
	return fine;
}

static bool run_cloud(const SaveSong* job) {
	char path[512], name[260], singer[160], picture[72], url[200];
	ScSong song;
	/* as the list has called it; else as it is called there */
	const bool known = Online_pathOf(job->id, path, sizeof(path));
	if (known) {
		OnlineSong_names(path, name, sizeof(name), singer, sizeof(singer));
		OnlineSong_picture(path, picture, sizeof(picture));
	} else if (Sc_song(OnlineSong_cloud(job->id), &song, job->should_stop)) {
		snprintf(name, sizeof(name), "%s", song.title);
		snprintf(singer, sizeof(singer), "%s", song.singer[0] ? song.singer : song.channel);
		snprintf(picture, sizeof(picture), "%s", song.picture);
	} else
		return false;
	size_t size = 0;
	uint8_t* cover = NULL;
	if (picture[0]) {
		Sc_picture(picture, true, url, sizeof(url));
		cover = picture_at(job, url, &size);
	}
	const bool fine = write_parts(job, name, singer, cover, size);
	free(cover);
	if (!fine && !stopped(job))
		Log_error("%s could not be saved: it broke off, or is of another kind\n", job->id);
	return fine;
}

/* One of YouTube's that it does not give: the same from SoundCloud, if it is there */
static bool run_instead(const SaveSong* job) {
	char path[512], name[260], singer[160];
	if (stopped(job) || !Online_pathOf(job->id, path, sizeof(path)))
		return false;
	OnlineSong_names(path, name, sizeof(name), singer, sizeof(singer));
	size_t size = 0;
	uint8_t* cover = picture_of(job, &size);
	const bool fine = write_parts(job, name, singer, cover, size);
	free(cover);
	return fine;
}

bool SaveSong_run(const SaveSong* job) {
	if (OnlineSong_cloud(job->id))
		return run_cloud(job);
	char singer[160], raw[800];
	Source source = {.job = job};
	YtFilm* film = Yt_film(job->id, job->should_stop);
	const YtStream* sound = film ? Yt_sound(film) : NULL;
	snprintf(raw, sizeof(raw), "%s.raw", job->path);
	const bool given = sound && open_source(&source, sound, raw);
	bool fine = given;
	if (fine) {
		size_t size = 0;
		uint8_t* cover = picture_of(job, &size);
		Yt_singer(film, singer, sizeof(singer));
		fine = write_song(&source, &(M4aNames){film->title, singer, cover, size});
		if (fine && job->captions)
			(void)Captions_save(film, job->language, job->captions, job->should_stop);
		free(cover);
	}
	if (source.file)
		fclose(source.file);
	NetReader_close(source.net);
	if (!given)
		fine = run_instead(job);
	if (fine)
		unlink(raw);
	else if (!stopped(job))
		Log_error("%s could not be saved from here: %s\n", job->id, !film ? "no answer" : !sound ? film->problem
																								 : "it broke off, or is of another kind");
	Yt_freeFilm(film);
	return fine;
}
