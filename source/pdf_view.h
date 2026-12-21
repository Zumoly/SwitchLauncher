#pragma once

#include <SDL2/SDL.h>
#include <stdbool.h>
#include <stddef.h>

typedef enum { PdfOpenFailed, PdfOpenReady, PdfOpenPassword } PdfOpenResult;

PdfOpenResult pdfOpen(const char *path, char *message, size_t messageSize);
bool pdfUnlock(const char *password, char *message, size_t messageSize);
int pdfPageCount(void);
SDL_Texture *pdfRenderPage(int page, char *message, size_t messageSize);
void pdfClose(void);
