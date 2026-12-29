#ifndef METEORIT_AUDIO_DRIVER_H
#define METEORIT_AUDIO_DRIVER_H

#include <stdint.h>

/* Общий протокол аудиосервера meteorit-audio и аудиодрайверов. */
#define AUDIO_STREAM_IPC_REQ        0x41554452u /* 'AUDR' */
#define AUDIO_STREAM_CMD_OPEN       1u
#define AUDIO_STREAM_CMD_START      2u
#define AUDIO_STREAM_CMD_STOP       3u
#define AUDIO_STREAM_CMD_CLOSE      4u
#define AUDIO_STREAM_RATE           48000u
#define AUDIO_STREAM_CHANNELS       2u
#define AUDIO_STREAM_BITS           16u
#define AUDIO_STREAM_FMT_S16LE      1u
#define AUDIO_STREAM_PERIOD_FRAMES  960u      /* 20 ms at 48 kHz */
#define AUDIO_STREAM_RING_HEADER    64u
#define AUDIO_STREAM_RING_FRAMES    16384u    /* ~341 ms */
#define AUDIO_STREAM_SHM_BYTES      (AUDIO_STREAM_RING_HEADER + \
                                     AUDIO_STREAM_RING_FRAMES * 4u)
#define AUDIO_STREAM_CAP_PLAYBACK   1u
#define AUDIO_STREAM_CAP_CAPTURE    2u

struct audio_stream_msg {
    uint32_t cmd;
    uint32_t shm_id;
    uint32_t rate;
    uint32_t channels;
    uint32_t bits;
    uint32_t format;
    uint32_t ring_frames;
    uint32_t period_frames;
    uint32_t caps;
    uint32_t capture_shm_id; /* >0: shm-кольцо для захвата (драйвер пишет) */
};

struct audio_stream_ring {
    volatile uint32_t write_frames;
    volatile uint32_t read_frames;
    volatile uint32_t capacity_frames;
    volatile uint32_t sample_rate;
    volatile uint32_t channels;
    volatile uint32_t bits;
    volatile uint32_t underruns;
    volatile uint32_t running;
    uint32_t reserved[8];
};

#endif /* METEORIT_AUDIO_DRIVER_H */
