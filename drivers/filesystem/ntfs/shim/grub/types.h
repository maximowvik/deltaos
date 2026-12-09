/* Minimal GRUB shim types for building GRUB's NTFS driver in deltaos.
 * Only the surface used by drivers/filesystem/ntfs/ntfs.c and
 * drivers/filesystem/ntfs/fshelp.c is provided.
 * deltaos targets little-endian x86, so the byte-order helpers are identity. */
#ifndef DELTA_GRUB_TYPES_H
#define DELTA_GRUB_TYPES_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

typedef uint8_t grub_uint8_t;
typedef int8_t grub_int8_t;
typedef uint16_t grub_uint16_t;
typedef int16_t grub_int16_t;
typedef uint32_t grub_uint32_t;
typedef int32_t grub_int32_t;
typedef uint64_t grub_uint64_t;
typedef int64_t grub_int64_t;
typedef uintptr_t grub_addr_t;
typedef size_t grub_size_t;
typedef long grub_ssize_t;
typedef int64_t grub_off_t;
typedef uint64_t grub_disk_addr_t;

#define GRUB_PACKED __attribute__((packed))
#define COMPILE_TIME_ASSERT(expr) typedef char grub_cta_##__LINE__[(expr) ? 1 : -1]
#define EXPORT_FUNC(x) x
#define EXPORT_VAR(x) x
#ifndef PRIuGRUB_SIZE
#define PRIuGRUB_SIZE "u"
#endif

static inline grub_uint16_t grub_le_to_cpu16(grub_uint16_t v) { return v; }
static inline grub_uint32_t grub_le_to_cpu32(grub_uint32_t v) { return v; }
static inline grub_uint64_t grub_le_to_cpu64(grub_uint64_t v) { return v; }
static inline grub_uint16_t grub_cpu_to_le16(grub_uint16_t v) { return v; }
static inline grub_uint32_t grub_cpu_to_le32(grub_uint32_t v) { return v; }
static inline grub_uint64_t grub_cpu_to_le64(grub_uint64_t v) { return v; }

static inline grub_uint16_t grub_get_unaligned16(const void *p)
{
    grub_uint16_t v;
    __builtin_memcpy(&v, p, sizeof(v));
    return v;
}
static inline grub_uint32_t grub_get_unaligned32(const void *p)
{
    grub_uint32_t v;
    __builtin_memcpy(&v, p, sizeof(v));
    return v;
}
static inline grub_uint64_t grub_get_unaligned64(const void *p)
{
    grub_uint64_t v;
    __builtin_memcpy(&v, p, sizeof(v));
    return v;
}
static inline void grub_set_unaligned16(void *p, grub_uint16_t v)
{
    __builtin_memcpy(p, &v, sizeof(v));
}
static inline void grub_set_unaligned32(void *p, grub_uint32_t v)
{
    __builtin_memcpy(p, &v, sizeof(v));
}
static inline void grub_set_unaligned64(void *p, grub_uint64_t v)
{
    __builtin_memcpy(p, &v, sizeof(v));
}

#endif
