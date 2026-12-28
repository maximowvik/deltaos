/* system/meteorit-vulkan/src/meteorit_venus.c — кодек потока команд Venus. */
#include "../include/meteorit_venus.h"

uint32_t met_vk_venus_get32(const uint8_t *p, uint32_t off)
{
    if (!p) return 0u;
    return (uint32_t)p[off] | ((uint32_t)p[off + 1u] << 8) |
           ((uint32_t)p[off + 2u] << 16) | ((uint32_t)p[off + 3u] << 24);
}

void met_vk_venus_put32(uint8_t *p, uint32_t off, uint32_t v)
{
    if (!p) return;
    p[off] = (uint8_t)(v & 0xFFu);
    p[off + 1u] = (uint8_t)((v >> 8) & 0xFFu);
    p[off + 2u] = (uint8_t)((v >> 16) & 0xFFu);
    p[off + 3u] = (uint8_t)((v >> 24) & 0xFFu);
}

int met_vk_venus_stream_emit(uint8_t *buf, uint32_t cap, uint32_t *len,
                             uint32_t opcode, uint32_t flags,
                             const uint32_t *args, uint32_t argc)
{
    uint32_t off, total, i;
    if (!buf || !len || cap < MET_VK_VENUS_HDR_SIZE)
        return 0;
    total = MET_VK_VENUS_HDR_SIZE + argc * 4u;
    if (*len > cap || total > cap - *len)
        return 0;
    off = *len;
    met_vk_venus_put32(buf, off + 0u, MET_VK_VENUS_MAGIC);
    met_vk_venus_put32(buf, off + 4u, opcode);
    met_vk_venus_put32(buf, off + 8u, flags);
    met_vk_venus_put32(buf, off + 12u, argc);
    for (i = 0u; i < argc; i++)
        met_vk_venus_put32(buf, off + MET_VK_VENUS_HDR_SIZE + i * 4u,
                           args ? args[i] : 0u);
    *len = off + total;
    return 1;
}

int met_vk_venus_stream_parse(const uint8_t *buf, uint32_t len, uint32_t *off,
                              met_vk_venus_view_t *out)
{
    uint32_t o, magic, argc, total;
    if (!buf || !off || !out)
        return -1;
    o = *off;
    if (o >= len)
        return 0;
    if (len - o < MET_VK_VENUS_HDR_SIZE)
        return -1;
    magic = met_vk_venus_get32(buf, o + 0u);
    if (magic != MET_VK_VENUS_MAGIC)
        return -1;
    out->opcode = met_vk_venus_get32(buf, o + 4u);
    out->flags = met_vk_venus_get32(buf, o + 8u);
    argc = met_vk_venus_get32(buf, o + 12u);
    if (argc > (len - o - MET_VK_VENUS_HDR_SIZE) / 4u)
        return -1;
    total = MET_VK_VENUS_HDR_SIZE + argc * 4u;
    out->dwords = argc;
    out->payload = buf + o + MET_VK_VENUS_HDR_SIZE;
    *off = o + total;
    return 1;
}
