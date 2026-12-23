#ifndef KERNEL_DRIVERPKG_H
#define KERNEL_DRIVERPKG_H

#include <stdint.h>

#include "driverpkg_parse.h"

/* kernel/driverpkg.h — загрузка внешних драйверов из /system/drivers/<name>/
 * (пункт 2.3.2). Каждый пакет: driver_manifest.json, <name>.drv (ELF64) и
 * необязательные *.conf / вспомогательные файлы. */

#define DRIVERPKG_MAX        64u
#define DRIVERPKG_PATH_MAX   64u

typedef struct driverpkg_info {
    char name[DRIVERPKG_NAME_MAX];
    char version[DRIVERPKG_VERSION_MAX];
    char path[DRIVERPKG_PATH_MAX];
    char binary[DRIVERPKG_FILE_MAX];
    char conf[DRIVERPKG_FILE_MAX];
    uint32_t driver_type;
    uint32_t max_restarts;
    uint32_t has_conf;
    uint32_t dep_count;
    char deps[DRIVERPKG_DEPS_MAX][DRIVERPKG_NAME_MAX];
    int state;
    int pid;
} driverpkg_info_t;

void driverpkg_init(void);
/* Загружает все пакеты из /system/drivers (если каталога нет — 0).
 * Любая ошибка пакета/ELF/загрузки приводит к BSOD. Возвращает число
 * загруженных пакетов. */
int driverpkg_load_boot(void);
int driverpkg_count(void);
int driverpkg_info_at(unsigned index, driverpkg_info_t *out);
/* Загрузить/выгрузить ранее просканированный пакет по имени. fatal=1
 * сохраняет прежнее boot-поведение: ошибка -> соответствующий BSOD. */
int driverpkg_load_by_name(const char *name, int fatal);
int driverpkg_unload_by_name(const char *name);
/* Hot-restart пакета (unload -> reload) с обновлением DRM-моста. */
int driverpkg_restart_by_name(const char *name);
/* Замена сломанного display-драйвера стандартным stdvga/консолью. */
int driverpkg_display_fallback(const char *failed_name);
int driverpkg_is_display_name(const char *name);

#endif /* KERNEL_DRIVERPKG_H */
