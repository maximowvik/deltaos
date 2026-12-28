#ifndef METEORIT_VENUS_H
#define METEORIT_VENUS_H

#include <stdint.h>

/* system/meteorit-vulkan/include/meteorit_venus.h — протокол Venus (L2.2).
 *
 * Поток состоит из команд с 16-байтовым заголовком:
 *   magic (u32) | opcode (u32) | flags (u32) | payload_dwords (u32)
 * затем payload_dwords 32-битных слов в little-endian. Команда описывает
 * операцию над ресурсами DeltaMemObject/venus-контекстом virtio-gpu. Поток
 * передаётся в драйвер чанками GPU3D_RPC_OP_VENUS_SUBMIT (execbuffer). */

#define MET_VK_VENUS_MAGIC       0x564B5231u /* "VKR1" */
#define MET_VK_VENUS_HDR_SIZE    16u
#define MET_VK_VENUS_STREAM_MAX  65536u

enum {
    MET_VK_VENUS_CMD_NOP = 0,
    MET_VK_VENUS_CMD_CREATE_BUFFER = 1,
    MET_VK_VENUS_CMD_DESTROY_BUFFER = 2,
    MET_VK_VENUS_CMD_FILL_BUFFER = 3,
    MET_VK_VENUS_CMD_COPY_BUFFER = 4,
    MET_VK_VENUS_CMD_DISPATCH = 5,
    MET_VK_VENUS_CMD_SUBMIT = 6,
    MET_VK_VENUS_CMD_PRESENT = 7,
    MET_VK_VENUS_CMD_CREATE_BLOB = 8,
    MET_VK_VENUS_CMD_SET_DEVICE_MEMORY = 9
};

typedef struct met_vk_venus_view {
    uint32_t opcode;
    uint32_t flags;
    uint32_t dwords;
    const uint8_t *payload;
} met_vk_venus_view_t;

uint32_t met_vk_venus_get32(const uint8_t *p, uint32_t off);
void met_vk_venus_put32(uint8_t *p, uint32_t off, uint32_t v);
/* Добавить команду в буфер. Возвращает 1 при успехе, 0 если не хватает
 * места. */
int met_vk_venus_stream_emit(uint8_t *buf, uint32_t cap, uint32_t *len,
                             uint32_t opcode, uint32_t flags,
                             const uint32_t *args, uint32_t argc);
/* Разобрать следующую команду. Возвращает 1, 0 — конец, -1 — ошибка. */
int met_vk_venus_stream_parse(const uint8_t *buf, uint32_t len, uint32_t *off,
                              met_vk_venus_view_t *out);

#endif /* METEORIT_VENUS_H */
