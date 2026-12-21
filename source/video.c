#include "video.h"

#include <stdio.h>
#include <stdatomic.h>
#include <string.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libavutil/mathematics.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

enum { AudioRate = 48000, AudioFrameBytes = 4, MaxPixels = 1920*1088, BufferedFrames = 4 };

typedef struct {
    AVFrame *image;
    double time, aspect;
} VideoFrame;

static struct {
    AVFormatContext *format;
    AVCodecContext *video, *audio;
    AVFrame *frame, *audioFrame, *display;
    AVPacket *packet;
    struct SwsContext *scaler;
    struct SwrContext *resampler;
    SDL_Texture *texture;
    SDL_Thread *worker;
    SDL_mutex *frameLock;
    SDL_AudioDeviceID device;
    uint8_t *samples;
    unsigned samplesCapacity;
    int videoStream, audioStream;
    int width, height;
    double aspect, origin, time, lastFrameTime, framePeriod;
    VideoFrame frames[BufferedFrames];
    unsigned head, count;
    Uint32 lastTick, finishedTick;
    atomic_bool stopping, decoded, decoderFailed, silent;
    bool started, paused, suspended, ended, failed;
} player;

static int decodeVideo(void *unused);

static int playbackInterrupted(void *unused)
{
    (void)unused;
    return atomic_load(&player.stopping);
}

static AVCodecContext *openDecoder(const AVStream *stream, enum AVCodecID id)
{
    if (!stream || stream->codecpar->codec_id != id) return NULL;
    const AVCodec *decoder = avcodec_find_decoder(id);
    if (!decoder) return NULL;
    AVCodecContext *codec = avcodec_alloc_context3(decoder);
    if (!codec) return NULL;
    codec->thread_count = 1;
    codec->max_pixels = MaxPixels;
    if (avcodec_parameters_to_context(codec,stream->codecpar) < 0 || avcodec_open2(codec,decoder,NULL) < 0)
        avcodec_free_context(&codec);
    return codec;
}

void videoClose(void)
{
    atomic_store(&player.stopping,true);
    if (player.worker) SDL_WaitThread(player.worker,NULL);
    if (player.device) SDL_CloseAudioDevice(player.device);
    if (player.texture) SDL_DestroyTexture(player.texture);
    sws_freeContext(player.scaler);
    swr_free(&player.resampler);
    av_freep(&player.samples);
    av_frame_free(&player.frame);
    av_frame_free(&player.audioFrame);
    av_frame_free(&player.display);
    for (int i = 0; i < BufferedFrames; ++i) av_frame_free(&player.frames[i].image);
    av_packet_free(&player.packet);
    avcodec_free_context(&player.video);
    avcodec_free_context(&player.audio);
    avformat_close_input(&player.format);
    if (player.frameLock) SDL_DestroyMutex(player.frameLock);
    memset(&player,0,sizeof(player));
}

static void openAudio(void)
{
    player.audioStream = av_find_best_stream(player.format,AVMEDIA_TYPE_AUDIO,-1,-1,NULL,0);
    if (player.audioStream < 0) return;
    player.audio = openDecoder(player.format->streams[player.audioStream],AV_CODEC_ID_AAC);
    if (player.audio) {
        const SDL_AudioSpec spec = {.freq=AudioRate,.format=AUDIO_S16SYS,.channels=2,.samples=1024};
        player.audioFrame = av_frame_alloc();
        if (player.audioFrame) player.device = SDL_OpenAudioDevice(NULL,0,&spec,NULL,0);
    }
    atomic_store(&player.silent,!player.device);
}

bool videoOpen(const char *path, char *message, size_t messageSize)
{
    char fileUrl[520];
    int urlLength = snprintf(fileUrl,sizeof(fileUrl),"file:%s",path);
    if (urlLength < 0 || (size_t)urlLength >= sizeof(fileUrl)) {
        snprintf(message,messageSize,"This video path is too long.");
        return false;
    }
    videoClose();
    av_log_set_level(AV_LOG_ERROR);
    const char *error = "Could not read this MP4 file.";
    player.format = avformat_alloc_context();
    if (player.format) {
        player.format->probesize = 512*1024;
        player.format->max_analyze_duration = AV_TIME_BASE;
        player.format->interrupt_callback.callback = playbackInterrupted;
    }
    if (!player.format || avformat_open_input(&player.format,fileUrl,av_find_input_format("mov"),NULL) < 0 ||
        avformat_find_stream_info(player.format,NULL) < 0) goto fail;
    error = "Built-in playback needs H.264 video up to 1080p.";
    player.videoStream = av_find_best_stream(player.format,AVMEDIA_TYPE_VIDEO,-1,-1,NULL,0);
    if (player.videoStream < 0) goto fail;
    AVStream *stream = player.format->streams[player.videoStream];
    if (stream->codecpar->width < 1 || stream->codecpar->height < 1 ||
        (int64_t)stream->codecpar->width*stream->codecpar->height > MaxPixels) goto fail;
    player.video = openDecoder(stream,AV_CODEC_ID_H264);
    if (!player.video) goto fail;
    error = "Could not allocate the MP4 player.";
    player.packet = av_packet_alloc();
    player.frame = av_frame_alloc();
    player.display = av_frame_alloc();
    player.frameLock = SDL_CreateMutex();
    if (!player.packet || !player.frame || !player.display || !player.frameLock) goto fail;
    for (int i = 0; i < BufferedFrames; ++i) {
        player.frames[i].image = av_frame_alloc();
        if (!player.frames[i].image) goto fail;
    }
    AVRational rate = av_guess_frame_rate(player.format,stream,NULL);
    player.framePeriod = rate.num > 0 && rate.den > 0 ? av_q2d(av_inv_q(rate)) : 1.0/30;
    player.origin = player.format->start_time == AV_NOPTS_VALUE ? 0 : player.format->start_time/(double)AV_TIME_BASE;
    openAudio();
    player.worker = SDL_CreateThreadWithStackSize(decodeVideo,"MP4 decode",512*1024,NULL);
    if (!player.worker) goto fail;
    message[0] = 0;
    return true;
fail:
    videoClose();
    snprintf(message,messageSize,"%s",error);
    return false;
}

bool videoIsOpen(void)
{
    return player.format != NULL;
}

bool videoIsPlaying(void)
{
    return videoIsOpen() && !player.paused && !player.suspended && !player.ended && !player.failed;
}

static bool uploadFrame(SDL_Renderer *renderer, const AVFrame *frame)
{
    if (!player.texture || player.width != frame->width || player.height != frame->height) {
        if (player.texture) SDL_DestroyTexture(player.texture);
        player.width = frame->width;
        player.height = frame->height;
        player.texture = SDL_CreateTexture(renderer,SDL_PIXELFORMAT_IYUV,SDL_TEXTUREACCESS_STREAMING,
            frame->width,frame->height);
        if (!player.texture) return false;
    }
    SDL_SetYUVConversionMode(frame->format == AV_PIX_FMT_YUVJ420P ? SDL_YUV_CONVERSION_JPEG : SDL_YUV_CONVERSION_AUTOMATIC);
    return SDL_UpdateYUVTexture(player.texture,NULL,frame->data[0],frame->linesize[0],
        frame->data[1],frame->linesize[1],frame->data[2],frame->linesize[2]) == 0;
}

static bool queueAudio(AVFrame *frame)
{
    if (!player.resampler) {
        AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
        if (swr_alloc_set_opts2(&player.resampler,&stereo,AV_SAMPLE_FMT_S16,AudioRate,
            &frame->ch_layout,frame->format,frame->sample_rate,0,NULL) < 0 || swr_init(player.resampler) < 0)
            return false;
    }
    int samples = swr_get_out_samples(player.resampler,frame->nb_samples);
    if (samples <= 0 || samples > AudioRate) return false;
    av_fast_malloc(&player.samples,&player.samplesCapacity,(size_t)samples*AudioFrameBytes);
    if (!player.samples) return false;
    samples = swr_convert(player.resampler,&player.samples,samples,(const uint8_t **)frame->extended_data,frame->nb_samples);
    return samples >= 0 && SDL_QueueAudio(player.device,player.samples,(Uint32)samples*AudioFrameBytes) == 0;
}

static void decodeAudio(const AVPacket *packet)
{
    if (!player.device || atomic_load(&player.silent) || avcodec_send_packet(player.audio,packet) < 0) return;
    while (avcodec_receive_frame(player.audio,player.audioFrame) == 0) {
        /* A full audio queue must not block reading the video stream. */
        if (SDL_GetQueuedAudioSize(player.device) <= AudioRate*AudioFrameBytes/2 && !queueAudio(player.audioFrame)) {
            atomic_store(&player.silent,true);
            SDL_ClearQueuedAudio(player.device);
            break;
        }
    }
}

static bool queueVideoFrame(double time)
{
    AVFrame *frame = player.frame;
    if (frame->width <= 0 || frame->height <= 0 || (int64_t)frame->width*frame->height > MaxPixels) return false;
    AVStream *stream = player.format->streams[player.videoStream];
    AVRational sar = av_guess_sample_aspect_ratio(player.format,stream,frame);
    double aspect = frame->width/(double)frame->height;
    if (sar.num > 0 && sar.den > 0) aspect *= av_q2d(sar);

    SDL_LockMutex(player.frameLock);
    while (player.count == BufferedFrames && !atomic_load(&player.stopping)) {
        SDL_UnlockMutex(player.frameLock);
        SDL_Delay(2);
        SDL_LockMutex(player.frameLock);
    }
    if (atomic_load(&player.stopping)) {
        SDL_UnlockMutex(player.frameLock);
        return false;
    }
    VideoFrame *slot = &player.frames[(player.head+player.count)%BufferedFrames];
    SDL_UnlockMutex(player.frameLock);
    /* Only the worker writes this unpublished slot. The reader cannot see it yet. */
    if (frame->format == AV_PIX_FMT_YUV420P || frame->format == AV_PIX_FMT_YUVJ420P) {
        av_frame_move_ref(slot->image,frame);
    } else {
        AVFrame *yuv = slot->image;
        yuv->format = AV_PIX_FMT_YUV420P;
        yuv->width = frame->width;
        yuv->height = frame->height;
        if (av_frame_get_buffer(yuv,32) < 0) return false;
        player.scaler = sws_getCachedContext(player.scaler,frame->width,frame->height,frame->format,
            yuv->width,yuv->height,AV_PIX_FMT_YUV420P,SWS_FAST_BILINEAR,NULL,NULL,NULL);
        if (!player.scaler || sws_scale(player.scaler,(const uint8_t *const *)frame->data,
            frame->linesize,0,frame->height,yuv->data,yuv->linesize) != yuv->height) return false;
    }
    slot->time = time;
    slot->aspect = aspect;
    SDL_LockMutex(player.frameLock);
    ++player.count;
    SDL_UnlockMutex(player.frameLock);
    return true;
}

static int decodeVideo(void *unused)
{
    (void)unused;
    double previousTime = -player.framePeriod;
    AVRational base = player.format->streams[player.videoStream]->time_base;
    while (!atomic_load(&player.stopping)) {
        int rc = avcodec_receive_frame(player.video,player.frame);
        if (rc == 0) {
            int64_t pts = player.frame->best_effort_timestamp;
            double time = pts == AV_NOPTS_VALUE ? previousTime+player.framePeriod : pts*av_q2d(base)-player.origin;
            if (!queueVideoFrame(time)) break;
            previousTime = time;
            continue;
        }
        if (rc == AVERROR_EOF) {
            decodeAudio(NULL);
            atomic_store(&player.decoded,true);
            return 0;
        }
        if (rc != AVERROR(EAGAIN)) break;
        rc = av_read_frame(player.format,player.packet);
        if (rc == AVERROR_EOF) {
            if (avcodec_send_packet(player.video,NULL) < 0) break;
        } else if (rc < 0) break;
        else {
            int stream = player.packet->stream_index;
            if (stream == player.videoStream) rc = avcodec_send_packet(player.video,player.packet);
            else if (stream == player.audioStream) decodeAudio(player.packet);
            av_packet_unref(player.packet);
            if (rc < 0) break;
        }
    }
    if (!atomic_load(&player.stopping)) atomic_store(&player.decoderFailed,true);
    return 0;
}

void videoTogglePause(void)
{
    if (!videoIsOpen() || player.ended || player.failed) return;
    player.paused = !player.paused;
    if (player.device)
        SDL_PauseAudioDevice(player.device,player.paused || player.suspended || !player.started);
    player.lastTick = SDL_GetTicks();
}

bool videoUpdate(SDL_Renderer *renderer, bool foreground)
{
    if (!videoIsOpen()) return false;
    Uint32 now = SDL_GetTicks();
    if (player.suspended == foreground) {
        player.suspended = !foreground;
        if (player.device) SDL_PauseAudioDevice(player.device,!foreground || player.paused || !player.started);
        player.lastTick = now;
    }
    if (!foreground || player.paused || player.ended || player.failed) return false;
    if (player.started) player.time += (now-player.lastTick)/1000.0;
    player.lastTick = now;
    bool ready = false;
    SDL_LockMutex(player.frameLock);
    while (player.count) {
        VideoFrame *slot = &player.frames[player.head];
        if (player.started && slot->time > player.time+0.004) break;
        av_frame_unref(player.display);
        av_frame_move_ref(player.display,slot->image);
        player.aspect = slot->aspect;
        player.lastFrameTime = slot->time;
        player.head = (player.head+1)%BufferedFrames;
        --player.count;
        ready = true;
        if (!player.started) break;
    }
    bool empty = !player.count;
    bool decoded = atomic_load(&player.decoded);
    SDL_UnlockMutex(player.frameLock);

    if (ready) {
        if (!uploadFrame(renderer,player.display)) goto fail;
        av_frame_unref(player.display);
        if (!player.started) {
            player.started = true;
            player.time = player.lastFrameTime;
            if (player.device) SDL_PauseAudioDevice(player.device,0);
        }
    }
    if (!empty) return ready;
    if (atomic_load(&player.decoderFailed)) goto fail;
    if (!decoded) {
        /* Keep displaying fresh frames when decoding is slower than real time. */
        if (player.time > player.lastFrameTime+0.20) player.time = player.lastFrameTime+0.20;
        return ready;
    }
    if (!player.started) goto fail;
    if (!player.finishedTick) player.finishedTick = now;
    if (!player.device || !SDL_GetQueuedAudioSize(player.device) || now-player.finishedTick > 1000) {
        if (player.device) SDL_ClearQueuedAudio(player.device);
        player.ended = true;
        return true;
    }
    return ready;
fail:
    player.failed = true;
    atomic_store(&player.stopping,true);
    if (player.device) {
        SDL_PauseAudioDevice(player.device,1);
        SDL_ClearQueuedAudio(player.device);
    }
    return true;
}

void videoDraw(SDL_Renderer *renderer, const SDL_Rect *bounds)
{
    if (!player.texture) return;
    float width = bounds->w, height = bounds->h;
    if (width/height > player.aspect) width = (float)(height*player.aspect);
    else height = (float)(width/player.aspect);
    SDL_FRect destination = {bounds->x+(bounds->w-width)/2,bounds->y+(bounds->h-height)/2,width,height};
    SDL_RenderCopyF(renderer,player.texture,NULL,&destination);
}

const char *videoStatus(void)
{
    if (player.failed) return "Video playback could not continue.";
    if (player.ended) return "Playback finished.";
    if (player.paused) return "Paused";
    if (!player.started) return "Opening video…";
    return atomic_load(&player.silent) ? "Playing without audio. Built-in playback supports AAC audio." : "";
}
