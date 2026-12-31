/* Pictures from files: how large one is out of its first bytes, and what SDL_image makes of it. */
#include "platform.h"

#include <SDL2/SDL_image.h>

#include "nxav/still_picture.h"

#define FILE_MOST (32 << 20)

static int big(const uint8_t* b, int n) {
	int value = 0;
	while (n--)
		value = value << 8 | *b++;
	return value;
}

static int little(const uint8_t* b, int n) {
	int value = 0;
	while (n--)
		value = value << 8 | b[n];
	return value;
}

/* A JPEG says it in the first of its frames, after whatever else it brings */
static bool jpeg_size(FILE* file, int* w, int* h) {
	uint8_t b[9];
	if (fseek(file, 2, SEEK_SET) != 0)
		return false;
	for (int i = 0; i < 400; i++) {
		int mark = fgetc(file);
		if (mark != 0xFF)
			return false;
		while (mark == 0xFF)
			mark = fgetc(file);
		if (mark == EOF || mark == 0xD9 || mark == 0xDA)
			return false;
		if (mark == 1 || (mark >= 0xD0 && mark <= 0xD8))
			continue;
		if (mark >= 0xC0 && mark <= 0xCF && mark != 0xC4 && mark != 0xC8 && mark != 0xCC) {
			if (fread(b, 1, 7, file) != 7)
				return false;
			*h = big(b + 3, 2);
			*w = big(b + 5, 2);
			return *w > 0 && *h > 0;
		}
		if (fread(b, 1, 2, file) != 2 || big(b, 2) < 2 || fseek(file, big(b, 2) - 2, SEEK_CUR) != 0)
			return false;
	}
	return false;
}

bool Picture_sizeOfFile(FILE* file, int* w, int* h) {
	uint8_t b[32] = {0};
	const long at = ftell(file);
	const size_t n = fseek(file, 0, SEEK_SET) == 0 ? fread(b, 1, sizeof(b), file) : 0;
	bool fine = false;
	if (n >= 24 && memcmp(b, "\x89PNG\r\n\x1a\n", 8) == 0) {
		*w = big(b + 16, 4), *h = big(b + 20, 4), fine = true;
	} else if (n >= 4 && b[0] == 0xFF && b[1] == 0xD8) {
		fine = jpeg_size(file, w, h);
	} else if (n >= 10 && memcmp(b, "GIF8", 4) == 0) {
		*w = little(b + 6, 2), *h = little(b + 8, 2), fine = true;
	} else if (n >= 26 && b[0] == 'B' && b[1] == 'M') {
		*w = little(b + 18, 4), *h = abs(little(b + 22, 4)), fine = true;
	} else if (n >= 30 && memcmp(b, "RIFF", 4) == 0 && memcmp(b + 8, "WEBPVP8", 7) == 0) {
		if (b[15] == ' ')
			*w = little(b + 26, 2) & 0x3FFF, *h = little(b + 28, 2) & 0x3FFF, fine = true;
		else if (b[15] == 'L')
			*w = (little(b + 21, 4) & 0x3FFF) + 1, *h = (little(b + 21, 4) >> 14 & 0x3FFF) + 1, fine = true;
		else if (b[15] == 'X')
			*w = little(b + 24, 3) + 1, *h = little(b + 27, 3) + 1, fine = true;
	}
	(void)fseek(file, at, SEEK_SET);
	return fine && *w > 0 && *h > 0;
}

bool Picture_sizeOf(const char* path, int* w, int* h) {
	FILE* file = fopen(path, "rb");
	const bool fine = file && Picture_sizeOfFile(file, w, h);
	if (file)
		fclose(file);
	return fine;
}

bool Picture_isTooLarge(const char* path, int side) {
	int w = 0, h = 0;
	return Picture_sizeOf(path, &w, &h) && (w > side || h > side);
}

static SDL_Surface* own_jpeg(const void* data, size_t size) {
	int w = 0, h = 0;
	const uint8_t* b = data;
	uint8_t* pixels = size > 3 && b[0] == 0xFF && b[1] == 0xD8 ? StillPicture_jpeg(data, size, PICTURE_SIDE_MOST, &w, &h) : NULL;
	SDL_Surface* from = pixels ? SDL_CreateRGBSurfaceWithFormatFrom(pixels, w, h, 32, w * 4, SDL_PIXELFORMAT_RGBA32) : NULL;
	SDL_Surface* s = from ? SDL_ConvertSurfaceFormat(from, SDL_PIXELFORMAT_ARGB8888, 0) : NULL;
	SDL_FreeSurface(from);
	free(pixels);
	return s;
}

SDL_Surface* Picture_read(const void* data, size_t size) {
	SDL_RWops* rw = size < FILE_MOST ? SDL_RWFromConstMem(data, (int)size) : NULL;
	SDL_Surface* s = rw ? IMG_Load_RW(rw, 1) : NULL;
	return s || !rw ? s : own_jpeg(data, size);
}

/* What SDL_image could not read, once more */
static SDL_Surface* own_jpeg_file(const char* path) {
	SDL_Surface* s = NULL;
	FILE* file = fopen(path, "rb");
	const long size = file && fseek(file, 0, SEEK_END) == 0 ? ftell(file) : 0;
	void* data = size > 0 && size < FILE_MOST && fseek(file, 0, SEEK_SET) == 0 ? malloc((size_t)size) : NULL;
	if (data && fread(data, 1, (size_t)size, file) == (size_t)size)
		s = own_jpeg(data, (size_t)size);
	free(data);
	if (file)
		fclose(file);
	return s;
}

SDL_Surface* Picture_load(const char* path) {
	if (Picture_isTooLarge(path, PICTURE_SIDE_MOST))
		return NULL;
	SDL_Surface* s = IMG_Load(path);
	s = s ? s : own_jpeg_file(path);
	if (!s || s->format->format == SDL_PIXELFORMAT_ARGB8888)
		return s;
	SDL_Surface* same = SDL_ConvertSurfaceFormat(s, SDL_PIXELFORMAT_ARGB8888, 0);
	SDL_FreeSurface(s);
	return same;
}
