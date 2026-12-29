#ifndef DELTA_AUDIO_SERVER_H
#define DELTA_AUDIO_SERVER_H

#include <stdint.h>

/* DeltaAudio Server — единый владелец аудиовыхода/входа в DeltaOS.
 * Модель графа: приложения создают узлы-источники/приёмники, порты и связи;
 * сервер микширует источники и маршрутизирует результат на устройства. */
#define DELTA_AUDIO_SERVER_IPC      0x41554453u /* 'AUDS' */
#define DELTA_AUDIO_SERVER_RESP     0x41554454u /* 'AUDT' */

#define MAX_NODES                   64u
#define MAX_PORTS                   128u
#define MAX_LINKS                   64u
#define MAX_DEVICES                 8u

#define DELTA_AUDIO_RATE            48000u
#define DELTA_AUDIO_CHANNELS        2u
#define DELTA_AUDIO_BITS            16u
#define DELTA_AUDIO_FMT_S16LE       1u
#define DELTA_AUDIO_FMT_F32LE       2u
#define DELTA_AUDIO_PERIOD_FRAMES   960u      /* 20 ms */
#define DELTA_AUDIO_RING_HEADER     64u
#define DELTA_AUDIO_RING_FRAMES     16384u    /* ~341 ms */
#define DELTA_AUDIO_RING_BYTES      (DELTA_AUDIO_RING_HEADER + \
                                     DELTA_AUDIO_RING_FRAMES * 4u)

typedef enum {
    NODE_TYPE_APP_SOURCE = 1,
    NODE_TYPE_APP_SINK,
    NODE_TYPE_DEVICE_SOURCE,
    NODE_TYPE_DEVICE_SINK,
    NODE_TYPE_MIXER,
    NODE_TYPE_RESAMPLER,
    NODE_TYPE_EFFECT
} node_type_t;

typedef void (*audio_process_callback_t)(float *buffer, uint32_t frames,
                                         void *user);

struct delta_audio_ring;

typedef struct {
    uint32_t id;
    node_type_t type;
    char name[32];
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t format;
    uint32_t shm_id;
    uint32_t buffer_size;
    int active;
    uint32_t latency_ms;
    audio_process_callback_t process_callback;
    void *user_data;
    /* Серверные поля: отображение shm-кольца клиента (для APP_SOURCE). */
    uint8_t *shm_mem;
    struct delta_audio_ring *ring;
} audio_node_t;

typedef struct {
    uint32_t id;
    uint32_t node_id;
    int is_input;
    uint32_t channels;
} audio_port_t;

typedef struct {
    uint32_t id;
    uint32_t output_port_id;
    uint32_t input_port_id;
    float volume; /* 0.0 .. 1.0 */
} audio_link_t;

typedef struct {
    uint32_t id;
    char name[32];
    int type; /* 0 = output, 1 = input */
    uint32_t node_id;
} audio_device_t;

typedef struct {
    audio_node_t nodes[MAX_NODES];
    audio_port_t ports[MAX_PORTS];
    audio_link_t links[MAX_LINKS];
    audio_device_t devices[MAX_DEVICES];
    uint32_t next_node_id;
    uint32_t next_port_id;
    uint32_t next_link_id;
    uint32_t mixer_node_id;
    uint32_t mixer_input_port_id;
    uint32_t mixer_output_port_id;
    int server_pid;
} delta_audio_server_t;

struct delta_audio_ring {
    volatile uint32_t write_frames;
    volatile uint32_t read_frames;
    volatile uint32_t capacity_frames;
    volatile uint32_t sample_rate;
    volatile uint32_t channels;
    volatile uint32_t format;
    volatile uint32_t underruns;
    volatile uint32_t running;
    uint32_t reserved[8];
};

#define AUDIO_MSG_CREATE_NODE       1u
#define AUDIO_MSG_CREATE_LINK       2u
#define AUDIO_MSG_SET_LINK_VOLUME   3u
#define AUDIO_MSG_DESTROY_NODE      4u
#define AUDIO_MSG_DESTROY_LINK      5u
#define AUDIO_MSG_QUERY             6u
#define AUDIO_MSG_SET_DEVICE_ROUTE  7u
#define AUDIO_MSG_SET_EFFECT        8u
#define AUDIO_MSG_SET_PROFILE       9u

#define AUDIO_NODE_FLAG_AUTOLINK    1u
#define AUDIO_NODE_FLAG_CAPTURE     2u

/* Типы эффектов для NODE_TYPE_EFFECT (effect_type в сообщении). */
#define AUDIO_EFFECT_NONE           0u
#define AUDIO_EFFECT_REVERB         1u
#define AUDIO_EFFECT_ECHO           2u
#define AUDIO_EFFECT_EQ             3u

/* Профили маршрутизации/обработки (AUDIO_MSG_SET_PROFILE). */
#define AUDIO_PROFILE_DEFAULT       0u
#define AUDIO_PROFILE_GAMES         1u
#define AUDIO_PROFILE_MUSIC         2u
#define AUDIO_PROFILE_VIDEO         3u

struct delta_audio_server_msg {
    uint32_t type;
    uint32_t node_type;
    uint32_t flags;
    uint32_t node_id;
    uint32_t port_id;
    uint32_t output_port_id;
    uint32_t input_port_id;
    uint32_t link_id;
    uint32_t shm_id;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t format;
    uint32_t buffer_frames;
    float volume;
    char name[32];
    uint32_t effect_type;
    float effect_param1;
    float effect_param2;
    float effect_param3;
    uint32_t profile;
};

struct delta_audio_server_resp {
    uint32_t status; /* 0 = OK, иначе отрицательный код */
    uint32_t node_id;
    uint32_t port_id;
    uint32_t out_port_id;
    uint32_t link_id;
    uint32_t mixer_node_id;
    uint32_t mixer_input_port_id;
    uint32_t mixer_output_port_id;
    uint32_t devices;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t nodes;
    uint32_t links;
    uint32_t profile;
    uint32_t device_node_ids[MAX_DEVICES];
    uint32_t device_kinds[MAX_DEVICES];
    char device_names[MAX_DEVICES][32];
};

#endif /* DELTA_AUDIO_SERVER_H */
