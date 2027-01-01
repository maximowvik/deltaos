#ifndef DELTA_METEORITD_IPC_H
#define DELTA_METEORITD_IPC_H

#include <stdint.h>
#include "../meteorit/include/meteorit/wire.h"

/* Компактный управляющий протокол клиент <-> meteoritd поверх
 * per-process mailbox DeltaIPC (лимит одного сообщения — 64 байта).
 * Транспорт: delta_ipc_send/recv, типы сообщений MD_IPC_*_TYPE. */

#define MD_IPC_MAGIC       0x4D444950u /* "MDIP" */
#define MD_IPC_VERSION     3u
#define MD_IPC_WIRE_SIZE   56u
#define MD_IPC_MAX_DAMAGE  8u
#define MD_IPC_DAMAGE_WIRE 8u /* int16 x,y + uint16 w,h */
#define MD_IPC_MAX_WIRE    (MD_IPC_WIRE_SIZE + MD_IPC_MAX_DAMAGE * MD_IPC_DAMAGE_WIRE)

/* GFX-012: версионированный расширенный провод (v4). Заголовок содержит
 * version и length; старый v3-провод остаётся байт-в-байт совместимым. */
#define MD_IPC_V4_MAGIC       0x4D444934u /* "MDI4" */
#define MD_IPC_V4_VERSION     4u
#define MD_IPC_V4_WIRE_SIZE   64u
#define MD_IPC_V4_MAX_WIRE    (MD_IPC_V4_WIRE_SIZE + \
                               MD_IPC_MAX_DAMAGE * MD_IPC_DAMAGE_WIRE)
#define MD_IPC_MAX_MESSAGE    MD_IPC_V4_MAX_WIRE
#define MD_IPC_REQ_TYPE    0x4D440001u
#define MD_IPC_RESP_TYPE   0x4D440002u
#define MD_IPC_EVENT_TYPE  0x4D440003u
#define MD_IPC_PROC_EXIT_TYPE 0x44455058u /* IPC_MAIL_TYPE_PROC_EXIT */

#define MD_IPC_KIND_REQ    1u
#define MD_IPC_KIND_RESP   2u
#define MD_IPC_KIND_EVENT  3u

/* 9.6.3: one-way запросы (COMMIT) обрабатываются без отправки RESP. */
#define MD_FLAG_NO_REPLY 0x80000000u

#define MD_OP_PING            1u
#define MD_OP_GET_INFO        2u
#define MD_OP_CREATE_SURFACE  3u
#define MD_OP_DESTROY_SURFACE 4u
#define MD_OP_ATTACH_MEM      5u
#define MD_OP_COMMIT          6u
#define MD_OP_FRAME_DONE      7u
#define MD_OP_FOCUS           8u
#define MD_OP_MOVE            9u
#define MD_OP_RESIZE          10u
#define MD_OP_MINIMIZE        11u
#define MD_OP_RAISE           12u
#define MD_OP_LOWER           13u
#define MD_OP_SET_RESOLUTION  14u
#define MD_OP_ACQUIRE_DISPLAY 15u
#define MD_OP_FENCE_WAIT      16u
#define MD_OP_SET_TITLE       17u
#define MD_OP_REQUEST_FRAME   18u
#define MD_OP_FENCE_SIGNAL    19u
#define MD_OP_GET_STATS       20u
#define MD_OP_SET_ICON       21u
#define MD_OP_SET_BUTTONS    22u
#define MD_OP_GET_STATS_EXT  23u /* v[0]=page -> 6 полей расширенной статистики */
#define MD_OP_SET_CURSOR     24u /* v[0]=surface_id, v[1]=MD_CURSOR_* */

/* GFX-012 (§17.5): явные сообщения управления поверхностью/кадром. */
#define MD_OP_HELLO          48u /* v[0]=max_version, v[1]=caps */
#define MD_OP_ATTACH         49u /* синоним MD_OP_ATTACH_MEM для v4 */
#define MD_OP_DAMAGE         50u /* v[0]=surface_id, damage[] -> pending */

/* Возможности HELLO. */
#define MD_IPC_CAP_DAMAGE        0x00000001u
#define MD_IPC_CAP_BUFFER_RELEASE 0x00000002u
#define MD_IPC_CAP_INPUT         0x00000004u
#define MD_IPC_CAP_V4            0x00000008u
#define MD_IPC_CAP_ALL           (MD_IPC_CAP_DAMAGE | \
                                  MD_IPC_CAP_BUFFER_RELEASE | \
                                  MD_IPC_CAP_INPUT | MD_IPC_CAP_V4)

/* Результаты приёма сообщения (GFX-012: отличаем пустой mailbox от
 * некорректного сообщения, чтобы отключить только плохого клиента). */
#define MD_IPC_RECV_OK       0
#define MD_IPC_RECV_NONE     1
#define MD_IPC_RECV_INVALID  2

/* 5.2: протокол клиента политики meteorit-wm <-> сервер meteoritd.
 * ATTACH/COUNT/SURFACE — чтение состояния (SURFACE: v[0]=index,
 * v[1]=0 -> id,owner,x,y,w,h; v[1]=1 -> flags,visible,minimized,focus,
 * buttons,z). FOCUS/MOVE/RAISE/DECOR — мутации, разрешены только
 * привязанному WM-клиенту. */
#define MD_OP_WM_ATTACH      30u /* () -> generation,w,h,count,focus,0 */
#define MD_OP_WM_COUNT       31u /* () -> count,focus,generation,order_count,0,0 */
#define MD_OP_WM_SURFACE     32u /* (index, page) -> 6 полей */
#define MD_OP_WM_FOCUS       33u /* (surface_id) -> 0 */
#define MD_OP_WM_MOVE        34u /* (surface_id, x, y) -> 0 */
#define MD_OP_WM_RAISE       35u /* (surface_id) -> 0 */
#define MD_OP_WM_DECOR       36u /* (surface_id, enabled) -> 0 */
/* Разделение Wayland-ролей: композитор владеет поверхностью/буфером/
 * композитингом (содержимое окна), meteorit-wm — политикой окон. */
#define MD_OP_WM_MINIMIZE    37u /* (surface_id, minimized) -> 0 */
#define MD_OP_WM_MAXIMIZE    38u /* (surface_id, mode: 0 restore, 1 max, 2 toggle) -> 0 */
#define MD_OP_WM_CLOSE       39u /* (surface_id) -> 0, клиенту уходит CLOSE */
#define MD_OP_WM_CONFIGURE   40u /* (surface_id, x, y, w, h) -> 0 */
#define MD_OP_WM_LOWER       41u /* (surface_id) -> 0 */
#define MD_OP_WM_BEGIN_MOVE  42u /* (surface_id) -> 0: начать интерактивный move */
#define MD_OP_WM_BEGIN_RESIZE 43u /* (surface_id, edge) -> 0: начать resize */
#define MD_OP_WM_CANCEL_GRAB 44u /* () -> 0 */
#define MD_OP_WM_METRICS     45u /* () -> w,h,taskbar_h,border_w,titlebar_h,title_gap */
#define MD_OP_WM_LAUNCH      46u /* (program_id) -> 0/-err; запрос на запуск окна через WM */
#define MD_OP_SERVICE_REGISTER 47u /* (service_id) -> 0; регистрация сервиса в meteoritd */

/* Идентификаторы программ для MD_OP_WM_LAUNCH (единая таблица для shell/WM). */
#define MD_PROGRAM_TERMINAL     1u
#define MD_PROGRAM_BTOP         2u
#define MD_PROGRAM_MC           3u
#define MD_PROGRAM_GLCUBE       4u
#define MD_PROGRAM_NOTEPAD      5u
#define MD_PROGRAM_GALLERY      6u
#define MD_PROGRAM_ENV_DESKTOP  7u
#define MD_PROGRAM_SHUTDOWN     8u /* системно-модальный диалог завершения работы */
#define MD_PROGRAM_FILES        9u /* графический файловый менеджер */
#define MD_PROGRAM_SOUND        10u /* панель управления звуком */
#define MD_PROGRAM_PLAYER       11u /* медиаплеер */
#define MD_PROGRAM_VIEWER       12u /* просмотрщик изображений */
#define MD_PROGRAM_MAX          12u

/* Идентификаторы сервисов для MD_OP_SERVICE_REGISTER. */
#define MD_SERVICE_SHELL        1u
#define MD_SERVICE_WIDGETS      2u
#define MD_SERVICE_GL           3u
#define MD_SERVICE_VULKAN       4u
#define MD_SERVICE_WM           5u

/* События композитор -> WM (MD_IPC_EVENT_TYPE, kind=EVENT). */
#define MD_EVENT_WM_INPUT    0x0200u /* v[0]=kind(0 move,1 down,2 up,3 key,4 keyup), ... */
#define MD_EVENT_WM_WINDOW   0x0201u /* v[0]=1 created / 2 destroyed, v[1]=sid, v[2]=owner */
#define MD_EVENT_WM_OUTPUT   0x0202u /* v[1]=w,v[2]=h,v[3]=taskbar_h,v[4]=border,v[5]=title_h */
#define MD_EVENT_WM_LAUNCH   0x0203u /* v[0]=program_id, v[1]=requester_pid */
/* 10.1.1: wire v2 ops (атрибуты вместо v[6]). */
#define MD_OP_ABI_INFO        METEORIT_WIRE_OP_ABI_INFO
#define MD_OP_STATS_V2        METEORIT_WIRE_OP_STATS
#define MD_EVENT_SURFACE_LOST 0x0101u
#define MD_EVENT_FRAME_DONE   0x0102u
/* GFX-012 (§17.5): v4-события композитор -> клиент. */
#define MD_EVENT_BUFFER_RELEASE 0x010Au /* v[0]=sid,v[1]=seq,v[2]=fence,v[3]=buf */
#define MD_EVENT_INPUT          0x010Bu /* v[0]=sid,v[1]=type,v[2]=code,
                                         * v[3]=value,v[4]=x,v[5]=y; status=buttons */

/* GFX-012: конечная очередь/частота. Токен-бакет на клиента: медленный
 * клиент не блокирует compositor, а поток запросов сверх burst отклоняется. */
#define MD_IPC_RATE_WINDOW_MS  1000u
#define MD_IPC_RATE_BURST      512u
#define MD_IPC_MAX_REQUEST_SIZE  MD_IPC_MAX_WIRE

typedef struct md_ipc_rate {
    uint32_t window_ms;
    uint32_t count;
    uint32_t dropped;
} md_ipc_rate_t;

typedef struct md_ipc_msg {
    uint32_t magic;
    uint16_t kind;
    uint16_t op;
    int32_t pid;          /* client: claimed pid; server: verified sender */
    uint32_t seq;
    int32_t status;
    uint32_t generation;  /* session generation; 0 only for initial discovery */
    uint32_t flags;
    uint32_t damage_count;
    uint32_t v[6];
    int32_t damage[MD_IPC_MAX_DAMAGE][4]; /* x, y, w, h (local coords) */
    uint32_t wire_version; /* 3 = legacy v[6], 2 = wire v2 attrs; не кодируется в legacy */
} md_ipc_msg_t;

int md_ipc_init(void);
unsigned md_ipc_encode(const md_ipc_msg_t *m, void *buf, unsigned cap);
int md_ipc_decode(const void *buf, unsigned len, md_ipc_msg_t *out);
/* 10.1.1: wire v2 и приёмник с legacy-shim. */
unsigned md_ipc_encode_v2(const md_ipc_msg_t *m, void *buf, unsigned cap);
int md_ipc_decode_v2(const void *buf, unsigned len, md_ipc_msg_t *out);
/* GFX-012: v4-провод с version/length, новый приёмник с различением
 * пустого mailbox и некорректного сообщения. */
unsigned md_ipc_encode_v4(const md_ipc_msg_t *m, void *buf, unsigned cap);
int md_ipc_decode_v4(const void *buf, unsigned len, md_ipc_msg_t *out);
int md_ipc_decode_any(const void *buf, unsigned len, md_ipc_msg_t *out);
int md_ipc_send_msg(int dst_pid, uint32_t type, const md_ipc_msg_t *m);
int md_ipc_recv_msg(uint32_t type, md_ipc_msg_t *m);
int md_ipc_recv_msg_from(uint32_t type, md_ipc_msg_t *m, int32_t *sender_out);
int md_ipc_recv_msg_from_ex(uint32_t type, md_ipc_msg_t *m,
                            int32_t *sender_out);
void md_ipc_rate_reset(md_ipc_rate_t *r);
int md_ipc_rate_allow(md_ipc_rate_t *r, uint32_t now_ms, uint32_t cost);
int md_ipc_recv_exit(int32_t *pid_out, int32_t *status_out);
int md_ipc_call(int dst_pid, uint16_t op, const uint32_t args[6],
                int32_t *status_out, uint32_t reply[6], uint32_t timeout_ms);

#endif /* DELTA_METEORITD_IPC_H */
