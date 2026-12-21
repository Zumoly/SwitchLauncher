#pragma once
#include <SDL2/SDL.h>
#include <stdbool.h>

bool mediaInit(SDL_Renderer *renderer);
void mediaClose(void);
bool mediaUnmountAssets(void);
bool mediaMountAssets(void);
int labelWidth(const char *line, int size);
void label(int x, int y, int width, int size, const char *line, SDL_Color color);
void labelInRow(int x, int y, int width, int height, int size, const char *line, SDL_Color color);
int splitCardTitle(const char *title, int width, int size, char lines[2][520]);
typedef struct { unsigned char *pixels; int width, height; } IconPixels;
IconPixels decodeIconPixels(const void *data, int bytes);
SDL_Texture *uploadIconPixels(const IconPixels *icon);
void freeIconPixels(IconPixels *icon);
SDL_Texture *decodeIcon(const void *data, int bytes);

unsigned char *makeForwarderJpeg(const unsigned char *image, int bytes, size_t *length);

unsigned char *fitNroJpeg(const unsigned char *image, int bytes, size_t capacity, size_t *length);

SDL_Texture *decodePreview(const void *data, int bytes);
SDL_Texture *decodeJpegPreview(const char *path);
