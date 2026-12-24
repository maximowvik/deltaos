/* system/meteorit/include/meteorit/abi.h — версии и общие ABI-примитивы
 * границ слоёв DeltaOS Meteorit (TODO 10.1.1).
 *
 * Заголовок не зависит от ОС и используется и ядром, и пользовательскими
 * библиотеками/сервисами. В структурах ABI нет сырых пользовательских
 * указателей: передаются только handle+generation, права и целочисленные
 * поля; копирование из/в user-space выполняет ядро. */
#ifndef METEORIT_ABI_H
#define METEORIT_ABI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define METEORIT_ABI_VERSION        1u
#define METEORIT_ABI_MIN_VERSION    1u
#define METEORIT_WIRE_VERSION       2u
#define METEORIT_BACKEND_ABI_VERSION 1u

/* Единый enum ошибок всех слоёв Meteorit. Числовые значения совместимы
 * с историческими METEORIT_ERR_* (см. meteorit.h). */
typedef enum meteorit_status {
    METEORIT_STATUS_OK              = 0,
    METEORIT_STATUS_STALE_GEN       = -2,
    METEORIT_STATUS_TIMEOUT         = -3,
    METEORIT_STATUS_DENIED          = -4,
    METEORIT_STATUS_INVALID         = -5,
    METEORIT_STATUS_BUSY            = -6,
    METEORIT_STATUS_NO_RES          = -7,
    METEORIT_STATUS_BUS             = -8,
    METEORIT_STATUS_SERVER          = -9,
    METEORIT_STATUS_VERSION_MISMATCH = -10,
    METEORIT_STATUS_STALE_HANDLE    = -11,
    METEORIT_STATUS_UNSUPPORTED     = -12,
    METEORIT_STATUS_NOT_FOUND       = -13
} meteorit_status_t;

#define METEORIT_STATUS_PERM_DENIED METEORIT_STATUS_DENIED

/* Права доступа к handle/поверхности. */
#define METEORIT_RIGHT_NONE     0x0000u
#define METEORIT_RIGHT_READ     0x0001u
#define METEORIT_RIGHT_WRITE    0x0002u
#define METEORIT_RIGHT_DISPLAY  0x0004u
#define METEORIT_RIGHT_COMPUTE  0x0008u
#define METEORIT_RIGHT_ADMIN    0x0010u
#define METEORIT_RIGHT_ALL      (METEORIT_RIGHT_READ | METEORIT_RIGHT_WRITE | \
                                 METEORIT_RIGHT_DISPLAY | METEORIT_RIGHT_COMPUTE | \
                                 METEORIT_RIGHT_ADMIN)

/* Типы объектов, на которые выдаётся handle. */
#define METEORIT_OBJECT_NONE    0u
#define METEORIT_OBJECT_SURFACE 1u
#define METEORIT_OBJECT_BUFFER  2u
#define METEORIT_OBJECT_FENCE   3u
#define METEORIT_OBJECT_BACKEND 4u

/* Безопасная ссылка на объект: пара id+generation. */
typedef struct meteorit_handle {
    uint32_t id;
    uint32_t generation;
} meteorit_handle_t;

/* Версионированный ABI-вызов kernel<->userspace. Структура не содержит
 * указателей и расширяется через version/size + reserved. */
#define METEORIT_ABI_CALL_MIN_SIZE 36u /* до поля status включительно */
#define METEORIT_ABI_OP_INFO          1u
#define METEORIT_ABI_OP_HANDLE_CREATE 2u
#define METEORIT_ABI_OP_HANDLE_QUERY  3u
#define METEORIT_ABI_OP_HANDLE_ACCESS 4u
#define METEORIT_ABI_OP_HANDLE_DESTROY 5u

#define METEORIT_FEATURE_HANDLE_GENERATION 0x0001u
#define METEORIT_FEATURE_RIGHTS            0x0002u
#define METEORIT_FEATURE_COPY_USER         0x0004u
#define METEORIT_FEATURE_WIRE_V2           0x0008u
#define METEORIT_FEATURE_BACKEND_VTABLE    0x0010u

typedef struct meteorit_abi_call {
    uint32_t version;          /* METEORIT_ABI_VERSION */
    uint32_t size;             /* задействованный размер структуры */
    uint32_t op;               /* METEORIT_ABI_OP_* */
    uint32_t flags;
    uint32_t rights;           /* запрошенные/выдаваемые права */
    uint32_t object_type;      /* METEORIT_OBJECT_* */
    uint32_t handle_id;
    uint32_t handle_gen;
    int32_t  status;           /* meteorit_status_t */
    uint32_t abi_version;
    uint32_t wire_version;
    uint32_t backend_version;
    uint32_t value;            /* object-specific value (например surface id) */
    uint32_t features;
    uint32_t reserved[4];
} meteorit_abi_call_t;

typedef struct meteorit_abi_info {
    uint32_t size;
    uint32_t abi_version;
    uint32_t min_abi_version;
    uint32_t wire_version;
    uint32_t backend_version;
    uint32_t features;
    uint32_t reserved[4];
} meteorit_abi_info_t;

#ifdef __cplusplus
}
#endif

#endif /* METEORIT_ABI_H */
