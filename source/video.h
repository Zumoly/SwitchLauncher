#pragma once

#include <SDL2/SDL.h>
#include <stdbool.h>
#include <stddef.h>

bool videoOpen(const char *path, char *message, size_t messageSize);
void videoClose(void);
bool videoIsOpen(void);
bool videoIsPlaying(void);
void videoTogglePause(void);
bool videoUpdate(SDL_Renderer *renderer, bool foreground);
void videoDraw(SDL_Renderer *renderer, const SDL_Rect *bounds);
const char *videoStatus(void);
