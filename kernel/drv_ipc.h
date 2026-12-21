#ifndef DELTA_DRV_IPC_H
#define DELTA_DRV_IPC_H

#include <stdint.h>

/* kernel/drv_ipc.h — IPC-доступ к запущенному серверу delta-driver.
 * Клиент (shell) отправляет команду в почтовый ящик процесса
 * /system/bin/delta-driver.elf; сервер отвечает текстом чанками. */

#define DRV_IPC_REQ_TYPE       0x44525651u
#define DRV_IPC_RESP_TYPE      0x44525652u
#define DRV_IPC_MSG_MAX        64u
#define DRV_IPC_CMD_MAX        55u
#define DRV_IPC_HDR_SIZE       16u
#define DRV_IPC_DATA_MAX       (DRV_IPC_MSG_MAX - DRV_IPC_HDR_SIZE)

typedef struct drv_ipc_request {
    uint32_t seq;
    uint32_t pid;
    char cmd[DRV_IPC_CMD_MAX + 1u];
} drv_ipc_request_t;

typedef struct drv_ipc_chunk {
    uint32_t seq;
    int32_t status;
    uint32_t offset;
    uint32_t total;
} drv_ipc_chunk_t;

#endif /* DELTA_DRV_IPC_H */
