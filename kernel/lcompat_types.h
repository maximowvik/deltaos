#ifndef KERNEL_LCOMPAT_TYPES_H
#define KERNEL_LCOMPAT_TYPES_H

#include <stdint.h>

#include "syscall.h"

/* kernel/lcompat_types.h — поддержка типов драйверов (TODO 2.2.2).
 *
 * Классы Linux-драйверов адаптированы к DeltaOS в виде реестров с
 * ограниченным числом слотов и таблицами операций:
 *   - input: события EV_KEY/EV_REL/EV_ABS и очередь чтения;
 *   - DRM/KMS: режимы дисплея, page flip и DPMS;
 *   - ALSA: PCM-устройства (open/close/set_params/read/write/trigger);
 *   - network: netdev с MAC, MTU, отправкой/приёмом и статистикой.
 *
 * Встроенные устройства: ALSA PCM "sndnull" (программный sink/source)
 * и network loopback "lo". Остальные классы заполняются драйверами
 * через API регистрации. */

#define LINUXK_TYPE_MAX          4u
#define LINUXK_TYPE_NAME_MAX     LCOMPAT_NAME_MAX
#define LINUXK_INPUT_QUEUE_MAX   16u
#define LINUXK_NET_MAX_PACKET    1536u

/* --- Input ------------------------------------------------------------- */

#define LINUXK_EV_SYN 0u
#define LINUXK_EV_KEY 1u
#define LINUXK_EV_REL 2u
#define LINUXK_EV_ABS 3u

typedef struct linuxk_input_event {
    uint32_t type;
    uint32_t code;
    int32_t value;
} linuxk_input_event_t;

typedef struct linuxk_input_ops {
    int (*open)(void *ctx, int flags);
    void (*close)(void *ctx);
    int (*set_led)(void *ctx, uint32_t code, int value);
} linuxk_input_ops_t;

typedef struct linuxk_input_desc {
    const char *name;
    const char *phys;
    const linuxk_input_ops_t *ops;
    void *ctx;
} linuxk_input_desc_t;

typedef struct linuxk_input_info {
    char name[LINUXK_TYPE_NAME_MAX];
    char phys[LINUXK_TYPE_NAME_MAX];
    int opened;
    uint32_t queued;
    uint32_t reported;
} linuxk_input_info_t;

int linuxk_input_register(const linuxk_input_desc_t *desc);
int linuxk_input_unregister(const char *name);
int linuxk_input_open(const char *name, int flags);
int linuxk_input_close(const char *name);
int linuxk_input_report(const char *name, uint32_t type, uint32_t code,
                        int32_t value);
int linuxk_input_poll(const char *name, linuxk_input_event_t *out);
int linuxk_input_set_led(const char *name, uint32_t code, int value);
int linuxk_input_info(const char *name, linuxk_input_info_t *out);

/* --- DRM/KMS ----------------------------------------------------------- */

typedef struct linuxk_drm_ops {
    int (*mode_set)(void *ctx, uint32_t width, uint32_t height, uint32_t bpp);
    int (*page_flip)(void *ctx, uint32_t fb_addr);
    int (*dpms)(void *ctx, int on);
} linuxk_drm_ops_t;

typedef struct linuxk_drm_desc {
    const char *name;
    const char *driver;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    const linuxk_drm_ops_t *ops;
    void *ctx;
} linuxk_drm_desc_t;

typedef struct linuxk_drm_info {
    char name[LINUXK_TYPE_NAME_MAX];
    char driver[LINUXK_TYPE_NAME_MAX];
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t max_width;
    uint32_t max_height;
    int connected;
    int dpms_on;
} linuxk_drm_info_t;

int linuxk_drm_register(const linuxk_drm_desc_t *desc);
int linuxk_drm_unregister(const char *name);
int linuxk_drm_mode_set(const char *name, uint32_t width, uint32_t height,
                        uint32_t bpp);
int linuxk_drm_page_flip(const char *name, uint32_t fb_addr);
int linuxk_drm_dpms(const char *name, int on);
int linuxk_drm_info(const char *name, linuxk_drm_info_t *out);

/* Расширенный контракт DRM/KMS (этап 7, 7.1.2): lease/fence, атомарный
 * commit и свойства. Расширение подключается после register(), чтобы
 * существующие драйверы и тесты сохраняли совместимость. */
#define LINUXK_DRM_CAP_LEASE    0x01u
#define LINUXK_DRM_CAP_FENCE    0x02u
#define LINUXK_DRM_CAP_ATOMIC   0x04u
#define LINUXK_DRM_CAP_PROPERTY 0x08u
#define LINUXK_DRM_CAP_ALL      (LINUXK_DRM_CAP_LEASE | LINUXK_DRM_CAP_FENCE | \
                                 LINUXK_DRM_CAP_ATOMIC | LINUXK_DRM_CAP_PROPERTY)

#define LINUXK_DRM_PROP_DPMS          1u
#define LINUXK_DRM_PROP_BRIGHTNESS    2u
#define LINUXK_DRM_PROP_FENCE_TIMEOUT 3u

typedef struct linuxk_drm_ext_ops {
    int (*fence_signal)(void *ctx, uint32_t fence_id);
    int (*fence_wait)(void *ctx, uint32_t fence_id, uint32_t timeout_ms);
    int (*atomic_commit)(void *ctx, uint32_t fb_addr, uint32_t flags);
    int (*set_property)(void *ctx, uint32_t prop, uint32_t value);
    int (*get_property)(void *ctx, uint32_t prop, uint32_t *value);
} linuxk_drm_ext_ops_t;

int linuxk_drm_extend(const char *name, uint32_t caps,
                      const linuxk_drm_ext_ops_t *ops, void *ctx);
uint32_t linuxk_drm_caps(const char *name);
int linuxk_drm_fence_signal(const char *name, uint32_t fence_id);
int linuxk_drm_fence_wait(const char *name, uint32_t fence_id,
                          uint32_t timeout_ms);
int linuxk_drm_atomic_commit(const char *name, uint32_t fb_addr,
                             uint32_t flags);
int linuxk_drm_set_property(const char *name, uint32_t prop, uint32_t value);
int linuxk_drm_get_property(const char *name, uint32_t prop, uint32_t *value);

/* --- ALSA -------------------------------------------------------------- */

#define LINUXK_ALSA_FMT_S16_LE 0u

typedef struct linuxk_alsa_params {
    uint32_t rate;
    uint32_t channels;
    uint32_t format;
    uint32_t period_bytes;
    uint32_t buffer_bytes;
} linuxk_alsa_params_t;

typedef struct linuxk_alsa_ops {
    int (*open)(void *ctx, int flags);
    int (*close)(void *ctx);
    int (*set_params)(void *ctx, const linuxk_alsa_params_t *params);
    int (*write)(void *ctx, const void *buf, uint32_t len);
    int (*read)(void *ctx, void *buf, uint32_t len);
    int (*trigger)(void *ctx, int start);
} linuxk_alsa_ops_t;

typedef struct linuxk_alsa_desc {
    const char *name;
    const char *driver;
    const linuxk_alsa_ops_t *ops;
    void *ctx;
} linuxk_alsa_desc_t;

typedef struct linuxk_alsa_info {
    char name[LINUXK_TYPE_NAME_MAX];
    char driver[LINUXK_TYPE_NAME_MAX];
    int opened;
    int running;
    linuxk_alsa_params_t params;
} linuxk_alsa_info_t;

int linuxk_alsa_register(const linuxk_alsa_desc_t *desc);
int linuxk_alsa_unregister(const char *name);
int linuxk_alsa_open(const char *name, int flags);
int linuxk_alsa_close(const char *name);
int linuxk_alsa_set_params(const char *name,
                           const linuxk_alsa_params_t *params);
int linuxk_alsa_write(const char *name, const void *buf, uint32_t len);
int linuxk_alsa_read(const char *name, void *buf, uint32_t len);
int linuxk_alsa_trigger(const char *name, int start);
int linuxk_alsa_info(const char *name, linuxk_alsa_info_t *out);

/* --- Network ----------------------------------------------------------- */

typedef struct linuxk_netdev_ops {
    int (*open)(void *ctx);
    void (*stop)(void *ctx);
    int (*start_xmit)(void *ctx, const void *data, uint32_t len);
    int (*poll_rx)(void *ctx, void *buf, uint32_t capacity);
} linuxk_netdev_ops_t;

typedef struct linuxk_netdev_desc {
    const char *name;
    const uint8_t *mac;
    uint32_t mtu;
    const linuxk_netdev_ops_t *ops;
    void *ctx;
} linuxk_netdev_desc_t;

typedef struct linuxk_netdev_stats {
    uint32_t tx_packets;
    uint32_t rx_packets;
    uint32_t tx_bytes;
    uint32_t rx_bytes;
    uint32_t tx_errors;
    uint32_t rx_errors;
} linuxk_netdev_stats_t;

typedef struct linuxk_netdev_info {
    char name[LINUXK_TYPE_NAME_MAX];
    uint8_t mac[6];
    uint32_t mtu;
    int up;
} linuxk_netdev_info_t;

int linuxk_netdev_register(const linuxk_netdev_desc_t *desc);
int linuxk_netdev_unregister(const char *name);
int linuxk_netdev_open(const char *name);
int linuxk_netdev_stop(const char *name);
int linuxk_netdev_send(const char *name, const void *data, uint32_t len);
int linuxk_netdev_receive(const char *name, void *buf, uint32_t capacity);
int linuxk_netdev_info(const char *name, linuxk_netdev_info_t *out);
int linuxk_netdev_stats(const char *name, linuxk_netdev_stats_t *out);
/* Перечисление зарегистрированных netdev-интерфейсов (SYS_NET_STATS).
 * index — порядковый номер среди используемых слотов (0..count-1).
 * Возвращает 1 и заполняет info/stats (любой указатель может быть NULL),
 * либо 0 за пределами списка. */
int linuxk_netdev_count(void);
int linuxk_netdev_get(unsigned index, linuxk_netdev_info_t *info,
                      linuxk_netdev_stats_t *stats);

/* Мост внешнего сетевого драйвера (процесс delta-driver.elf).
 * Драйвер регистрирует netdev, забирает TX-пакеты через tx_pop и
 * передаёт принятые кадры в rx_push. Пакетные очереди ограничены
 * LINUXK_NET_MAX_PACKET, владение слотом проверяется по pid процесса. */
#define LINUXK_NET_EXT_MAX 2u
int linuxk_netdev_external_register(const char *name, const uint8_t mac[6],
                                    uint32_t mtu, int owner_pid);
int linuxk_netdev_external_unregister(int slot, int owner_pid);
int linuxk_netdev_external_tx_pop(int slot, int owner_pid,
                                  void *buf, uint32_t capacity);
int linuxk_netdev_external_rx_push(int slot, int owner_pid,
                                   const void *data, uint32_t len);
void linuxk_netdev_external_cleanup_pid(int owner_pid);

/* Общая инициализация слоя типов драйверов. */
void lcompat_types_init(void);
int lcompat_types_ready(void);

#endif /* KERNEL_LCOMPAT_TYPES_H */
