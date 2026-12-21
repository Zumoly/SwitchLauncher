#include <SDL2/SDL.h>
#include <dirent.h>
#include <limits.h>
#include <math.h>
#include <mpg123.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#define OV_EXCLUDE_STATIC_CALLBACKS
#include <vorbis/vorbisfile.h>
#include "audio.h"

#define SAMPLE_RATE 48000
#define RING_FRAMES 65536
#define BLOCK_FRAMES 2048
#define REFILL_BLOCKS 4

typedef enum { NoTrack, Wav, Mp3, Ogg } TrackFormat;
typedef struct {
    TrackFormat format;
    SDL_RWops *wav;
    uint32_t wavRemaining;
    mpg123_handle *mp3;
    OggVorbis_File ogg;
    int oggSection;
    SDL_AudioStream *converter;
    bool ended, played;
    char name[256];
} Player;

static const char *builtIn[] = {
    "romfs:/music/Blue Hour.wav",
    "romfs:/music/Cloud Circuit.wav",
    "romfs:/music/Sundown Arcade.wav"
};
#define BUILTIN_COUNT (sizeof(builtIn) / sizeof(*builtIn))

static SDL_AudioDeviceID device;
static bool mpgReady, musicEnabled, musicPaused, effectsEnabled, paused = true;
static MusicMode mode;
static float musicGain = 0.60f;
static char **custom;
static size_t customCount, trackCursor, failures;

static Player player;
static float ring[RING_FRAMES][2];
static size_t readFrame, writeFrame, queuedFrames;
static UiSound effect;
static unsigned effectFrame, effectLength;
static NotificationSound notification;
static unsigned notificationFrame, notificationLength;

static TrackFormat fileFormat(const char *name)
{
    const char *suffix = strrchr(name, '.');
    if (!suffix) return NoTrack;
    if (!strcasecmp(suffix, ".wav")) return Wav;
    if (!strcasecmp(suffix, ".mp3")) return Mp3;
    if (!strcasecmp(suffix, ".ogg")) return Ogg;
    return NoTrack;
}

static int comparePaths(const void *a, const void *b)
{
    const char *const *left = a, *const *right = b;
    return strcasecmp(*left, *right);
}

static void clearCustom(void)
{
    for (size_t i = 0; i < customCount; ++i) free(custom[i]);
    free(custom);
    custom = NULL;
    customCount = 0;
    trackCursor = 0;
}

static void scanCustom(void)
{
    clearCustom();
    mkdir("sdmc:/switch", 0777);
    mkdir("sdmc:/switch/SwitchLauncher", 0777);
    mkdir(CUSTOM_MUSIC_PATH, 0777);
    DIR *directory = opendir(CUSTOM_MUSIC_PATH);
    if (!directory) return;
    size_t capacity = 0;
    struct dirent *entry;
    while ((entry = readdir(directory))) {
        if (entry->d_name[0] == '.' || !fileFormat(entry->d_name)) continue;
        char path[1024];
        int size = snprintf(path, sizeof(path), CUSTOM_MUSIC_PATH "/%s", entry->d_name);
        if (size < 0 || (size_t)size >= sizeof(path)) continue;
        struct stat file;
        if (stat(path, &file) || !S_ISREG(file.st_mode)) continue;
        if (customCount == capacity) {
            size_t expanded = capacity ? capacity * 2 : 16;
            char **list = realloc(custom, expanded * sizeof(*custom));
            if (!list) break;
            custom = list;
            capacity = expanded;
        }
        char *saved = strdup(path);
        if (!saved) break;
        custom[customCount++] = saved;
    }
    closedir(directory);
    if (customCount) qsort(custom, customCount, sizeof(*custom), comparePaths);
}

static void closeTrack(void)
{
    if (player.wav) SDL_RWclose(player.wav);
    if (player.mp3) mpg123_delete(player.mp3);
    if (player.format == Ogg) ov_clear(&player.ogg);
    if (player.converter) SDL_FreeAudioStream(player.converter);
    player = (Player){0};
}

static bool converter(int rate, SDL_AudioFormat format, int channels)
{
    if (rate < 8000 || rate > 192000 || (channels != 1 && channels != 2)) return false;
    player.converter = SDL_NewAudioStream(format, channels, rate, AUDIO_F32SYS, 2, SAMPLE_RATE);
    return player.converter != NULL;
}

static bool openWav(const char *path)
{
    player.wav = SDL_RWFromFile(path, "rb");
    if (!player.wav) return false;
    SDL_RWops *file = player.wav;
    if (SDL_ReadLE32(file) != SDL_FOURCC('R','I','F','F')) return false;
    SDL_ReadLE32(file);
    if (SDL_ReadLE32(file) != SDL_FOURCC('W','A','V','E')) return false;
    Sint64 fileSize = SDL_RWsize(file);
    unsigned rate = 0, channels = 0, alignment = 0;
    SDL_AudioFormat format = 0;
    for (int chunk = 0; chunk < 128; ++chunk) {
        Uint32 tag = SDL_ReadLE32(file);
        Uint32 size = SDL_ReadLE32(file);
        Sint64 start = SDL_RWtell(file);
        if (start < 0 || start > fileSize || size > (Uint64)(fileSize-start)) return false;
        if (tag == SDL_FOURCC('f','m','t',' ') && size >= 16) {
            unsigned encoding = SDL_ReadLE16(file);
            channels = SDL_ReadLE16(file);
            rate = SDL_ReadLE32(file);
            SDL_ReadLE32(file);
            alignment = SDL_ReadLE16(file);
            unsigned bits = SDL_ReadLE16(file);
            if (encoding == 1 && bits == 8) format = AUDIO_U8;
            else if (encoding == 1 && bits == 16) format = AUDIO_S16LSB;
            else if (encoding == 1 && bits == 32) format = AUDIO_S32LSB;
            else if (encoding == 3 && bits == 32) format = AUDIO_F32LSB;
            else return false;
            if (alignment != channels * (bits / 8)) return false;
        } else if (tag == SDL_FOURCC('d','a','t','a')) {
            if (!format || !alignment || !size || size % alignment) return false;
            player.wavRemaining = size;
            return converter(rate, format, channels);
        }
        if (SDL_RWseek(file, start + size + (size & 1), RW_SEEK_SET) < 0) return false;
    }
    return false;
}

static bool openMp3(const char *path)
{
    if (!mpgReady) return false;
    player.mp3 = mpg123_new(NULL, NULL);
    if (!player.mp3) return false;
    const long *rates;
    size_t count;
    mpg123_rates(&rates, &count);
    mpg123_format_none(player.mp3);
    for (size_t i = 0; i < count; ++i)
        mpg123_format(player.mp3, rates[i], MPG123_MONO | MPG123_STEREO, MPG123_ENC_SIGNED_16);
    long rate;
    int channels, encoding;
    return mpg123_open(player.mp3, path) == MPG123_OK
        && mpg123_getformat(player.mp3, &rate, &channels, &encoding) == MPG123_OK
        && encoding == MPG123_ENC_SIGNED_16 && converter(rate, AUDIO_S16SYS, channels);
}

static bool openTrack(const char *path)
{
    bool valid = false;
    switch (fileFormat(path)) {
        case Wav:
            player.format = Wav;
            valid = openWav(path);
            break;
        case Mp3:
            player.format = Mp3;
            valid = openMp3(path);
            break;
        case Ogg:
            if (!ov_fopen(path, &player.ogg)) {
                player.format = Ogg;
                vorbis_info *info = ov_info(&player.ogg, 0);
                valid = info && converter(info->rate, AUDIO_S16LSB, info->channels);
            }
            break;
        default:
            break;
    }
    if (!valid) {
        closeTrack();
        return false;
    }
    const char *base = strrchr(path, '/');
    snprintf(player.name, sizeof(player.name), "%s", base ? base + 1 : path);
    return true;
}

static size_t trackCycle(void)
{
    if (mode == MusicCustom) return customCount;
    if (mode != MusicMixed || !customCount) return BUILTIN_COUNT;
    return 2*BUILTIN_COUNT*customCount;
}

static const char *nextPath(void)
{
    size_t cycle = trackCycle();
    if (!cycle) return NULL;
    size_t index = trackCursor % cycle;
    trackCursor = (index+1)%cycle;
    if (mode == MusicCustom) return custom[index];
    if (mode == MusicMixed && customCount)
        return index%2 ? custom[(index/2)%customCount] : builtIn[(index/2)%BUILTIN_COUNT];
    return builtIn[index];
}

static bool fillConverter(void)
{
    unsigned char raw[8192];
    size_t bytes = 0;
    switch (player.format) {
        case Wav: {
            size_t request = player.wavRemaining < sizeof(raw) ? player.wavRemaining : sizeof(raw);
            bytes = SDL_RWread(player.wav, raw, 1, request);
            player.wavRemaining -= bytes;
            player.ended = bytes < request || !player.wavRemaining;
            break;
        }
        case Mp3: {
            int result = mpg123_read(player.mp3, raw, sizeof(raw), &bytes);
            // The converter was configured from the initial MPEG stream.
            player.ended = result != MPG123_OK;
            break;
        }
        case Ogg: {
            int section = player.oggSection;
            long result = ov_read(&player.ogg, (char *)raw, sizeof(raw), 0, 2, 1, &section);
            if (result == OV_HOLE) return true;
            if (result <= 0 || section != player.oggSection) player.ended = true;
            else bytes = (size_t)result;
            break;
        }
        default:
            return false;
    }
    if (bytes && SDL_AudioStreamPut(player.converter, raw, (int)bytes) < 0) return false;
    return !player.ended || SDL_AudioStreamFlush(player.converter) == 0;
}

static void mix(void *userdata, Uint8 *stream, int bytes)
{
    (void)userdata;
    float *samples = (float *)stream;
    size_t frames = (size_t)bytes / (2 * sizeof(float));
    for (size_t i = 0; i < frames; ++i) {
        float left = 0, right = 0, sound = 0;
        if (queuedFrames && !musicPaused) {
            left = musicGain * ring[readFrame][0];
            right = musicGain * ring[readFrame][1];
            readFrame = (readFrame + 1) % RING_FRAMES;
            --queuedFrames;
        }
        if (effectFrame < effectLength) {
            float t = (float)effectFrame / SAMPLE_RATE;
            float tail = 1.0f - (float)effectFrame / effectLength;
            float attack = effectFrame < 120 ? effectFrame / 120.0f : 1.0f;
            float frequency = effect == SoundConfirm ? 880 : effect == SoundBack ? 404 : 630;
            sound = 0.15f * attack * tail * tail * sinf(6.2831853f * frequency * t);
            ++effectFrame;
        }
        if (notificationFrame < notificationLength) {
            unsigned frame = notificationFrame++;
            unsigned segment = notification == NotificationDing ? notificationLength : notificationLength/2;
            unsigned offset = frame % segment;
            float attack = offset < 180 ? offset/180.0f : 1.0f;
            float tail = 1.0f-offset/(float)segment;
            float frequency = notification == NotificationDing ? 1250.0f :
                notification == NotificationChime ? (frame < segment ? 660.0f : 990.0f) :
                (frame < segment ? 710.0f : 570.0f);
            float wave = sinf(6.2831853f*frequency*offset/SAMPLE_RATE);
            if (notification == NotificationDing)
                wave = 0.8f*wave+0.2f*sinf(6.2831853f*frequency*2.13f*offset/SAMPLE_RATE);
            sound += 0.22f*attack*tail*tail*wave;
        }
        samples[i*2] = fmaxf(-1.0f, fminf(1.0f, left + sound));
        samples[i*2+1] = fmaxf(-1.0f, fminf(1.0f, right + sound));
    }
}

bool audioResumeDevice(void)
{
    if (device) return true;
    SDL_AudioSpec want = {.freq = SAMPLE_RATE, .format = AUDIO_F32SYS, .channels = 2,
        .samples = 1024, .callback = mix};
    device = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0);
    return device != 0;
}

void audioSuspendDevice(void)
{
    if (device) SDL_CloseAudioDevice(device);
    device = 0;
    paused = true;
}

bool audioInit(void)
{
    scanCustom();
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0 || !audioResumeDevice()) return false;
    mpgReady = mpg123_init() == MPG123_OK;
    return true;
}

void audioClose(void)
{
    audioSuspendDevice();
    closeTrack();
    if (mpgReady) mpg123_exit();
    clearCustom();
}

void audioNext(void)
{
    closeTrack();
    failures = 0;
    if (device) SDL_LockAudioDevice(device);
    readFrame = writeFrame = queuedFrames = 0;
    if (device) SDL_UnlockAudioDevice(device);
}

void audioPrevious(void)
{
    size_t cycle = trackCycle();
    if (!cycle) return;
    trackCursor = (trackCursor+cycle-(2%cycle))%cycle;
    audioNext();
}

void audioRescan(void)
{
    scanCustom();
    audioNext();
}

void audioConfigure(bool music, bool effects, MusicMode newMode, int volume)
{
    if (music != musicEnabled || newMode != mode) {
        if (newMode != mode) trackCursor = 0;
        audioNext();
    }
    if (device) SDL_LockAudioDevice(device);
    if (music != musicEnabled) musicPaused = false;
    musicEnabled = music;
    mode = newMode;
    musicGain = (volume < 0 ? 0 : volume > 100 ? 100 : volume) / 100.0f;
    effectsEnabled = effects;
    if (!effects) effectLength = effectFrame = notificationLength = notificationFrame = 0;
    if (device) SDL_UnlockAudioDevice(device);
}

bool audioIsMusicPaused(void)
{
    return musicPaused;
}

void audioToggleMusicPause(void)
{
    if (!device || !musicEnabled) return;
    SDL_LockAudioDevice(device);
    musicPaused = !musicPaused;
    SDL_UnlockAudioDevice(device);
}

void audioSound(UiSound sound)
{
    if (!device || !effectsEnabled) return;
    SDL_LockAudioDevice(device);
    effect = sound;
    effectFrame = 0;
    effectLength = sound == SoundMove ? 1440 : 2880;
    SDL_UnlockAudioDevice(device);
}

void audioNotification(NotificationSound sound)
{
    if (!device || !effectsEnabled) return;
    SDL_LockAudioDevice(device);
    notification = sound;
    notificationFrame = 0;
    notificationLength = sound == NotificationDing ? 16000 : sound == NotificationChime ? 19200 : 10000;
    SDL_UnlockAudioDevice(device);
}

static bool refillMusic(void)
{
    SDL_LockAudioDevice(device);
    size_t buffered = queuedFrames;
    SDL_UnlockAudioDevice(device);
    if (buffered > RING_FRAMES - BLOCK_FRAMES) return false;

    if (!player.converter) {
        const char *path = nextPath();
        if (!path || !openTrack(path)) {
            ++failures;
            return false;
        }
    }
    float block[BLOCK_FRAMES][2];
    for (int read = 0; read < 4 && !player.ended
        && SDL_AudioStreamAvailable(player.converter) < (int)sizeof(block); ++read) {
        if (!fillConverter()) {
            closeTrack();
            ++failures;
            return false;
        }
    }
    int bytes = SDL_AudioStreamGet(player.converter, block, sizeof(block));
    if (bytes <= 0) {
        if (bytes < 0 || player.ended) {
            bool played = player.played;
            closeTrack();
            if (!played) ++failures;
        }
        return false;
    }
    failures = 0;
    player.played = true;
    size_t frames = (size_t)bytes / sizeof(*block);
    SDL_LockAudioDevice(device);
    for (size_t i = 0; i < frames; ++i) {
        ring[writeFrame][0] = block[i][0];
        ring[writeFrame][1] = block[i][1];
        writeFrame = (writeFrame+1) % RING_FRAMES;
    }
    queuedFrames += frames;
    SDL_UnlockAudioDevice(device);
    return true;
}

void audioUpdate(bool focused)
{
    if (!device) return;
    if (focused == paused) {
        paused = !focused;
        SDL_PauseAudioDevice(device, paused);
    }
    if (!focused || !musicEnabled || musicPaused) return;
    size_t limit = mode == MusicCustom ? customCount : BUILTIN_COUNT;
    if (mode == MusicMixed && customCount) {
        size_t longest = customCount > BUILTIN_COUNT ? customCount : BUILTIN_COUNT;
        limit = longest * 2;
    }
    if (failures >= limit) return;

    for (int block = 0; block < REFILL_BLOCKS && failures < limit; ++block)
        if (!refillMusic()) break;
}

bool audioAvailable(void) { return device != 0; }
size_t audioCustomCount(void) { return customCount; }
const char *audioTrackName(void) { return player.name[0] ? player.name : NULL; }

