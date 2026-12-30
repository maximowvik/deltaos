#ifndef KERNEL_DRIVERPKG_PARSE_H
#define KERNEL_DRIVERPKG_PARSE_H

#include <stdint.h>

#include "syscall.h"

/* kernel/driverpkg_parse.h — разбор driver_manifest.json внешнего драйвера
 * (формат пункта 2.3.2). Парсер не зависит от ядра и тестируется на хосте. */

#define DRIVERPKG_FORMAT_VERSION 1u
#define DRIVERPKG_NAME_MAX        20u /* включая NUL; путь < USRDRV_PATH_MAX */
#define DRIVERPKG_VERSION_MAX     16u
#define DRIVERPKG_FILE_MAX        32u
#define DRIVERPKG_DEPS_MAX         4u
#define DRIVERPKG_DESC_MAX       256u /* человекочитаемое описание (необязательное) */

typedef struct driverpkg_manifest {
    uint32_t format;
    char name[DRIVERPKG_NAME_MAX];
    char version[DRIVERPKG_VERSION_MAX];
    char binary[DRIVERPKG_FILE_MAX];
    char conf[DRIVERPKG_FILE_MAX];
    uint32_t has_conf;
    uint32_t driver_type;
    uint32_t max_restarts;
    uint32_t ring; /* логический ring-класс: 1 system или 2 service (default 2) */
    uint32_t dep_count;
    char deps[DRIVERPKG_DEPS_MAX][DRIVERPKG_NAME_MAX];
    char description[DRIVERPKG_DESC_MAX];
} driverpkg_manifest_t;

int driverpkg_parse_manifest(const char *json, unsigned len,
                             driverpkg_manifest_t *out);
int driverpkg_name_valid(const char *name);
int driverpkg_file_valid(const char *name, const char *suffix, unsigned cap);

#endif /* KERNEL_DRIVERPKG_PARSE_H */
