#include "pdf_view.h"
#include "media.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

static fz_context *context;
static pdf_document *document;
static int pages;

void pdfClose(void)
{
    if (context) {
        pdf_drop_document(context,document);
        fz_drop_context(context);
    }
    context = NULL;
    document = NULL;
    pages = 0;
}

PdfOpenResult pdfOpen(const char *path, char *message, size_t messageSize)
{
    pdfClose();
    context = fz_new_context(NULL,NULL,24*1024*1024);
    if (!context) {
        snprintf(message,messageSize,"Could not allocate the PDF viewer.");
        return PdfOpenFailed;
    }
    bool password = false;
    fz_var(password);
    fz_try(context) {
        document = pdf_open_document(context,path);
        password = pdf_needs_password(context,document);
        if (!password) pages = pdf_count_pages(context,document);
    }
    fz_catch(context) {
        snprintf(message,messageSize,"Could not open PDF: %.100s",fz_caught_message(context));
        pdfClose();
        return PdfOpenFailed;
    }
    if (password) return PdfOpenPassword;
    if (pages > 0) {
        message[0] = 0;
        return PdfOpenReady;
    }
    snprintf(message,messageSize,"This PDF has no readable pages.");
    pdfClose();
    return PdfOpenFailed;
}

bool pdfUnlock(const char *password, char *message, size_t messageSize)
{
    if (!context || !document) return false;
    fz_try(context) {
        if (pdf_authenticate_password(context,document,password))
            pages = pdf_count_pages(context,document);
    }
    fz_catch(context) {
        snprintf(message,messageSize,"Could not unlock PDF: %.100s",fz_caught_message(context));
        return false;
    }
    if (pages > 0) {
        message[0] = 0;
        return true;
    }
    snprintf(message,messageSize,"PDF password incorrect or document unavailable.");
    return false;
}

int pdfPageCount(void)
{
    return pages;
}

SDL_Texture *pdfRenderPage(int number, char *message, size_t messageSize)
{
    if (!context || !document || number < 0 || number >= pages) return NULL;
    pdf_page *page = NULL;
    fz_pixmap *pixmap = NULL;
    unsigned char *pixels = NULL;
    int width = 0, height = 0;
    fz_var(page);
    fz_var(pixmap);
    fz_var(pixels);
    fz_var(width);
    fz_var(height);
    fz_try(context) {
        page = pdf_load_page(context,document,number);
        fz_rect bounds = pdf_bound_page(context,page);
        float longest = fmaxf(bounds.x1-bounds.x0,bounds.y1-bounds.y0);
        if (!isfinite(longest) || longest <= 0)
            fz_throw(context,FZ_ERROR_GENERIC,"Invalid PDF page size");
        float scale = 1920.0f/longest;
        pixmap = fz_new_pixmap_from_page(context,&page->super,fz_scale(scale,scale),fz_device_rgb(context),0);
        width = fz_pixmap_width(context,pixmap);
        height = fz_pixmap_height(context,pixmap);
        if (width <= 0 || height <= 0 || width > 1922 || height > 1922 ||
            fz_pixmap_components(context,pixmap) != 3)
            fz_throw(context,FZ_ERROR_GENERIC,"Invalid rendered PDF page");
        pixels = malloc((size_t)width*height*4);
        if (!pixels) fz_throw(context,FZ_ERROR_MEMORY,"Not enough memory for PDF page");
        const unsigned char *source = fz_pixmap_samples(context,pixmap);
        int stride = fz_pixmap_stride(context,pixmap);
        for (int y = 0; y < height; ++y) {
            const unsigned char *row = source+(size_t)y*stride;
            unsigned char *out = pixels+(size_t)y*width*4;
            for (int x = 0; x < width; ++x) {
                out[x*4] = row[x*3];
                out[x*4+1] = row[x*3+1];
                out[x*4+2] = row[x*3+2];
                out[x*4+3] = 255;
            }
        }
    }
    fz_always(context) {
        fz_drop_pixmap(context,pixmap);
        fz_drop_page(context,(fz_page *)page);
    }
    fz_catch(context) {
        free(pixels);
        snprintf(message,messageSize,"Could not render PDF page: %.95s",fz_caught_message(context));
        return NULL;
    }
    IconPixels image = {pixels,width,height};
    SDL_Texture *texture = uploadIconPixels(&image);
    free(pixels);
    if (texture) {
        SDL_SetTextureScaleMode(texture,SDL_ScaleModeLinear);
        message[0] = 0;
    } else snprintf(message,messageSize,"Could not display the PDF page.");
    return texture;
}
