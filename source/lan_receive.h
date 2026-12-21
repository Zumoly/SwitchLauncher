#pragma once
#include <pthread.h>
#include "sd_files.h"

enum { ReceiveListening, ReceiveOffered, ReceiveAccept, ReceiveDecline, ReceiveBusy };

enum { LanPeerLimit = 32 };
typedef struct {
    char address[32], alias[128], model[64], fingerprint[96];
} LanPeer;

typedef struct {
    pthread_mutex_t lock;
    LanPeer peers[LanPeerLimit];
    size_t peerCount;
    atomic_uint peerRevision;
    atomic_bool announceNow, accepting;
    char directory[SD_PATH_SIZE], peer[32];
    LanPeer offer;
    size_t offered;
    unsigned offerSerial;
    atomic_bool stop, done, ready;
    atomic_int state;
    atomic_uint notification, received, ipv4;
    atomic_uint_fast64_t receivedBytes, totalBytes;
    atomic_bool peerRegistered;
    char error[128];
} LanReceive;

void *lanReceiveRun(void *context);
