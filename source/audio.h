#pragma once
#include <stdbool.h>
#include <stddef.h>

#define CUSTOM_MUSIC_PATH "sdmc:/switch/SwitchLauncher/music"

typedef enum { MusicBuiltIn, MusicCustom, MusicMixed, MusicModeCount } MusicMode;
typedef enum { SoundMove, SoundConfirm, SoundBack } UiSound;
typedef enum { NotificationDing, NotificationChime, NotificationPulse, NotificationCount } NotificationSound;

bool audioInit(void);
void audioClose(void);
void audioSuspendDevice(void);
bool audioResumeDevice(void);
void audioUpdate(bool focused);
void audioConfigure(bool music, bool effects, MusicMode mode, int volume);
void audioNext(void);
bool audioIsMusicPaused(void);
void audioToggleMusicPause(void);
void audioPrevious(void);
void audioRescan(void);
void audioSound(UiSound sound);
void audioNotification(NotificationSound sound);
bool audioAvailable(void);
size_t audioCustomCount(void);
const char *audioTrackName(void);
