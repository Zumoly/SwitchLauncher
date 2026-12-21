#include <switch.h>
#include <stdio.h>
#include <stdlib.h>
#include <setjmp.h>
#include <jpeglib.h>
#include "media.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#define STBI_ONLY_TGA
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 2048
#include "stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

static SDL_Renderer *screen;
static stbtt_fontinfo font, sharedFont;
static bool haveShared;
static unsigned char *fontData;
static bool haveRomfs;

typedef struct {
    SDL_Texture *texture;
    int size, code, left, top, width, height, advance;
} Glyph;

enum { GlyphWays = 4, GlyphBuckets = 512 };
static Glyph glyphs[GlyphBuckets*GlyphWays];
static unsigned char glyphVictims[GlyphBuckets];

bool mediaMountAssets(void)
{
    if (!haveRomfs) haveRomfs = R_SUCCEEDED(romfsInit());
    return haveRomfs;
}

bool mediaUnmountAssets(void)
{
    if (haveRomfs && R_FAILED(romfsExit())) return false;
    haveRomfs = false;
    return true;
}

bool mediaInit(SDL_Renderer *renderer)
{
    screen = renderer;
    if (R_SUCCEEDED(plInitialize(PlServiceType_User))) {
        PlFontData shared;
        if (R_SUCCEEDED(plGetSharedFontByType(&shared, PlSharedFontType_Standard)))
            haveShared = stbtt_InitFont(&sharedFont, shared.address, 0);
        if (!haveShared) plExit();
    }
    if (!mediaMountAssets()) return haveShared;
    FILE *file = fopen("romfs:/font.ttf", "rb");
    if (!file) return haveShared;
    fseek(file, 0, SEEK_END);
    long bytes = ftell(file);
    rewind(file);
    if (bytes > 0) fontData = malloc(bytes);
    bool loaded = fontData && fread(fontData, 1, bytes, file) == (size_t)bytes
        && stbtt_InitFont(&font, fontData, 0);
    fclose(file);
    if (!loaded) {
        free(fontData);
        fontData = NULL;
    }
    return loaded || haveShared;
}

void mediaClose(void)
{
    for (size_t i = 0; i < sizeof(glyphs) / sizeof(*glyphs); ++i)
        if (glyphs[i].texture) SDL_DestroyTexture(glyphs[i].texture);
    free(fontData);
    if (haveShared) plExit();
    mediaUnmountAssets();
}

static Glyph *getGlyph(int code, int size)
{
    unsigned hash = (unsigned)code*0x9e3779b1u ^ (unsigned)size*0x85ebca6bu;
    unsigned bucket = (hash ^ (hash >> 16)) % GlyphBuckets;
    Glyph *ways = &glyphs[bucket*GlyphWays], *glyph = NULL;
    for (int way = 0; way < GlyphWays; ++way) {
        if (ways[way].size == size && ways[way].code == code) return &ways[way];
        if (!ways[way].size && !glyph) glyph = &ways[way];
    }
    if (!glyph) glyph = &ways[glyphVictims[bucket]++ % GlyphWays];
    if (glyph->texture) SDL_DestroyTexture(glyph->texture);
    *glyph = (Glyph){.size=size,.code=code};
    const stbtt_fontinfo *face = fontData ? &font : &sharedFont;
    if (!stbtt_FindGlyphIndex(face,code) && haveShared) face = &sharedFont;
    if (!stbtt_FindGlyphIndex(face,code)) code = '?';
    float scale = stbtt_ScaleForPixelHeight(face, size);
    int advance, bearing;
    stbtt_GetCodepointHMetrics(face, code, &advance, &bearing);
    glyph->advance = (int)(advance * scale + 0.5f);
    unsigned char *alpha = stbtt_GetCodepointBitmap(face, scale, scale, code,
        &glyph->width, &glyph->height, &glyph->left, &glyph->top);
    if (!alpha) return glyph;
    SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, glyph->width,
        glyph->height, 32, SDL_PIXELFORMAT_RGBA32);
    if (surface) {
        for (int y = 0; y < glyph->height; ++y) {
            unsigned char *row = (unsigned char *)surface->pixels + y * surface->pitch;
            for (int x = 0; x < glyph->width; ++x) {
                row[4*x] = row[4*x+1] = row[4*x+2] = 255;
                row[4*x+3] = alpha[y*glyph->width+x];
            }
        }
        glyph->texture = SDL_CreateTextureFromSurface(screen, surface);
        SDL_FreeSurface(surface);
    }
    stbtt_FreeBitmap(alpha, NULL);
    return glyph;
}

static int nextCodepoint(const unsigned char **cursor)
{
    unsigned char first = *(*cursor)++;
    if (first < 128) return first;
    int count = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : first >= 0xC2 ? 1 : 0;
    if (!count || first > 0xF4) return '?';
    int code = first & (0x7F >> (count + 1));
    for (int i = 0; i < count; ++i) {
        unsigned char next = **cursor;
        if ((next & 0xC0) != 0x80) return '?';
        ++*cursor;
        code = (code << 6) | (next & 63);
    }
    return code;
}

int labelWidth(const char *line, int size) 
{
    const unsigned char *cursor = (const unsigned char *)line;
    int width = 0;
    while (*cursor) width += getGlyph(nextCodepoint(&cursor), size)->advance;
    return width;
}

void label(int x, int y, int width, int size, const char *line, SDL_Color color)
{
    const unsigned char *cursor = (const unsigned char *)line;
    int end = x + width;
    while (*cursor) {
        int code = nextCodepoint(&cursor);
        Glyph *glyph = getGlyph(code, size);
        if (x + glyph->advance > end) break;
        if (glyph->texture) {
            SDL_SetTextureColorMod(glyph->texture, color.r, color.g, color.b);
            SDL_SetTextureAlphaMod(glyph->texture,color.a);
            SDL_Rect target = {x + glyph->left, y + size + glyph->top,
                glyph->width, glyph->height};
            SDL_RenderCopy(screen, glyph->texture, NULL, &target);
        }
        x += glyph->advance;
    }
}

void labelInRow(int x, int y, int width, int height, int size, const char *line, SDL_Color color)
{
    const unsigned char *cursor = (const unsigned char *)line;
    int top = 0, bottom = 0, used = 0;
    bool hasInk = false;
    while (*cursor) {
        Glyph *glyph = getGlyph(nextCodepoint(&cursor), size);
        used += glyph->advance;
        if (used > width) break;
        if (!glyph->height) continue;
        if (!hasInk || glyph->top < top) top = glyph->top;
        if (!hasInk || glyph->top+glyph->height > bottom) bottom = glyph->top+glyph->height;
        hasInk = true;
    }
    if (hasInk)
        label(x, y+(height-(bottom-top))/2-size-top, width, size, line, color);
}

static const unsigned char *fittingPrefix(const unsigned char *text, int width, int size,
    const unsigned char **wordBreak)
{
    const unsigned char *end = text;
    int used = 0;
    while (*end) {
        const unsigned char *next = end;
        int code = nextCodepoint(&next);
        int advance = getGlyph(code, size)->advance;
        if (used+advance > width) break;
        if (wordBreak && code == ' ') *wordBreak = end;
        used += advance;
        end = next;
    }
    return end;
}

int splitCardTitle(const char *title, int width, int size, char lines[2][520])
{
    const unsigned char *start = (const unsigned char *)title;
    const unsigned char *wordBreak = NULL;
    const unsigned char *end = fittingPrefix(start, width, size, &wordBreak);
    if (*end && wordBreak && wordBreak > start && *end != ' ') end = wordBreak;
    size_t first = (size_t)(end-start);
    snprintf(lines[0], 520, "%.*s", (int)first, (const char *)start);
    lines[1][0] = 0;
    while (*end == ' ') ++end;
    if (!*end) return 1;
    start = end;
    end = fittingPrefix(start, width, size, NULL);
    bool shortened = *end != 0;
    if (shortened) {
        end = fittingPrefix(start, width-labelWidth("...", size), size, NULL);
        while (end > start && end[-1] == ' ') --end;
    }
    snprintf(lines[1], 520, "%.*s%s", (int)(end-start), (const char *)start,
        shortened ? "..." : "");
    return 2;
}

static IconPixels decodeJpegPixels(const char *path, const void *data, int bytes, int limit);

static IconPixels decodePixels(const void *data, int bytes, int limit)
{
    int width = 0, height = 0, channels;
    unsigned char *pixels = NULL;
    if (data && bytes >= 3 && !memcmp(data,"\xff\xd8\xff",3)) {
        IconPixels jpeg = decodeJpegPixels(NULL,data,bytes,limit);
        pixels = jpeg.pixels;
        width = jpeg.width;
        height = jpeg.height;
    }
    if (!pixels) pixels = stbi_load_from_memory(data,bytes,&width,&height,&channels,4);
    if (!pixels) return (IconPixels){0};
    int w = width, h = height;
    unsigned char *small = NULL;
    int longest = w > h ? w : h;
    if (longest > limit) {
        w = width*limit/longest;
        h = height*limit/longest;
        if (!w) w = 1;
        if (!h) h = 1;
        small = malloc((size_t)w*h*4);
        if (!small) {
            stbi_image_free(pixels);
            return (IconPixels){0};
        }
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int sx = x*width/w, sy = y*height/h;
                memcpy(small+((size_t)y*w+x)*4, pixels+((size_t)sy*width+sx)*4, 4);
            }
        }
    }
    if (small) {
        stbi_image_free(pixels);
        pixels = small;
    }
    return (IconPixels){pixels,w,h};
}

IconPixels decodeIconPixels(const void *data, int bytes)
{
    return decodePixels(data,bytes,256);
}

void freeIconPixels(IconPixels *icon)
{
    stbi_image_free(icon->pixels);
    *icon = (IconPixels){0};
}

SDL_Texture *uploadIconPixels(const IconPixels *icon)
{
    if (!icon->pixels) return NULL;
    SDL_Texture *texture = SDL_CreateTexture(screen,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STATIC,
        icon->width,icon->height);
    if (texture && SDL_UpdateTexture(texture,NULL,icon->pixels,icon->width*4) < 0) {
        SDL_DestroyTexture(texture);
        return NULL;
    }
    if (texture) SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_BLEND);
    return texture;
}

static SDL_Texture *decodeImage(const void *data, int bytes, int limit)
{
    IconPixels icon = decodePixels(data,bytes,limit);
    SDL_Texture *texture = uploadIconPixels(&icon);
    if (texture && limit > 256) SDL_SetTextureScaleMode(texture,SDL_ScaleModeLinear);
    freeIconPixels(&icon);
    return texture;
}


SDL_Texture *decodeIcon(const void *data, int bytes) { return decodeImage(data,bytes,256); }
SDL_Texture *decodePreview(const void *data, int bytes) { return decodeImage(data,bytes,1920); }

typedef struct {
    struct jpeg_decompress_struct decoder;
    struct jpeg_error_mgr error;
    jmp_buf failure;
    FILE *file;
    unsigned char *pixels;
} JpegPreview;

static void jpegPreviewError(j_common_ptr common)
{
    JpegPreview *job = common->client_data;
    longjmp(job->failure,1);
}

static IconPixels decodeJpegPixels(const char *path, const void *data, int bytes, int limit)
{
    JpegPreview *job = calloc(1,sizeof(*job));
    if (!job) return (IconPixels){0};
    if (path) job->file = fopen(path,"rb");
    if ((path && !job->file) || (!path && (!data || bytes <= 0))) {
        free(job);
        return (IconPixels){0};
    }
    job->decoder.err = jpeg_std_error(&job->error);
    job->error.error_exit = jpegPreviewError;
    job->decoder.client_data = job;
    IconPixels image = {0};
    if (setjmp(job->failure)) goto done;
    jpeg_create_decompress(&job->decoder);
    struct jpeg_decompress_struct *decoder = &job->decoder;
    decoder->mem->max_memory_to_use = 64L*1024*1024;
    if (job->file) jpeg_stdio_src(decoder,job->file);
    else jpeg_mem_src(decoder,data,(unsigned long)bytes);
    if (jpeg_read_header(decoder,TRUE) != JPEG_HEADER_OK || !decoder->image_width ||
        !decoder->image_height || (uint64_t)decoder->image_width*decoder->image_height > 80000000 ||
        decoder->data_precision != 8) goto done;
    decoder->scale_num = 1;
    decoder->scale_denom = 1;
    jpeg_calc_output_dimensions(decoder);
    while (decoder->scale_denom < 8 &&
        (decoder->output_width > (unsigned)limit || decoder->output_height > (unsigned)limit)) {
        decoder->scale_denom *= 2;
        jpeg_calc_output_dimensions(decoder);
    }
    if (decoder->output_width > 4096 || decoder->output_height > 4096 ||
        (uint64_t)decoder->output_width*decoder->output_height > 4096*2048) goto done;
    bool cmyk = decoder->jpeg_color_space == JCS_CMYK || decoder->jpeg_color_space == JCS_YCCK;
    decoder->out_color_space = cmyk ? JCS_CMYK : JCS_EXT_RGBA;
    if (!jpeg_start_decompress(decoder) || decoder->output_components != 4) goto done;
    size_t stride = (size_t)decoder->output_width*4;
    job->pixels = malloc(stride*decoder->output_height);
    if (!job->pixels) goto done;
    while (decoder->output_scanline < decoder->output_height) {
        JSAMPROW row = job->pixels+decoder->output_scanline*stride;
        if (jpeg_read_scanlines(decoder,&row,1) != 1) goto done;
        if (cmyk) {
            for (size_t x = 0; x < stride; x += 4) {
                unsigned black = decoder->saw_Adobe_marker ? row[x+3] : 255-row[x+3];
                for (int c = 0; c < 3; ++c)
                    row[x+c] = (unsigned char)((decoder->saw_Adobe_marker ? row[x+c] : 255-row[x+c])*black/255);
                row[x+3] = 255;
            }
        }
    }
    if (!jpeg_finish_decompress(decoder)) goto done;
    image = (IconPixels){job->pixels,(int)decoder->output_width,(int)decoder->output_height};
    job->pixels = NULL;
done:
    jpeg_destroy_decompress(&job->decoder);
    if (job->file) fclose(job->file);
    free(job->pixels);
    free(job);
    return image;
}

SDL_Texture *decodeJpegPreview(const char *path)
{
    IconPixels image = decodeJpegPixels(path,NULL,0,1920);
    SDL_Texture *texture = uploadIconPixels(&image);
    if (texture) SDL_SetTextureScaleMode(texture,SDL_ScaleModeLinear);
    freeIconPixels(&image);
    return texture;
}

typedef struct {
    unsigned char *data;
    size_t size, capacity;
    bool failed;
} JpegOutput;

static void writeJpegChunk(void *context, void *data, int size)
{
    JpegOutput *output = context;
    if (output->failed || (size_t)size > output->capacity-output->size) {
        output->failed = true;
        return;
    }
    memcpy(output->data+output->size, data, (size_t)size);
    output->size += (size_t)size;
}

static unsigned char *makeSquareJpeg(const unsigned char *image, int bytes, size_t *length, size_t capacity, bool fit)
{
    IconPixels decoded = decodePixels(image,bytes,1280);
    int width = decoded.width, height = decoded.height;
    unsigned char *pixels = decoded.pixels;
    if (!pixels) return NULL;
    unsigned char *rgb = malloc(256*256*3);
    JpegOutput output = {.data = malloc(capacity), .capacity = capacity};
    if (!rgb || !output.data) {
        free(rgb);
        free(output.data);
        stbi_image_free(pixels);
        return NULL;
    }
    int side = width < height ? width : height;
    for (int y=0; y<256; ++y) {
        for (int x=0; x<256; ++x) {
            int sx = (width-side)/2+x*side/256, sy = (height-side)/2+y*side/256;
            const unsigned char *pixel = pixels+4*((size_t)sy*width+sx);
            unsigned char *out = rgb+3*(y*256+x);
            for (int c=0; c<3; ++c) out[c] = (pixel[c]*pixel[3]+22*(255-pixel[3]))/255;
        }
    }
    const int qualities[] = {90,75,60,45,30,15,5,1};
    bool ok = false;
    for (size_t i = 0; i < (fit ? sizeof(qualities)/sizeof(*qualities) : 1); ++i) {
        output.size = 0;
        output.failed = false;
        ok = stbi_write_jpg_to_func(writeJpegChunk,&output,256,256,3,rgb,qualities[i]) &&
            !output.failed && output.size;
        if (ok) break;
    }
    free(rgb);
    stbi_image_free(pixels);
    if (!ok) {
        free(output.data);
        return NULL;
    }
    *length = output.size;
    return output.data;
}


unsigned char *makeForwarderJpeg(const unsigned char *image, int bytes, size_t *length)
{
    return makeSquareJpeg(image,bytes,length,0x20000,false);
}

unsigned char *fitNroJpeg(const unsigned char *image, int bytes, size_t capacity, size_t *length)
{
    return makeSquareJpeg(image,bytes,length,capacity,true);
}
