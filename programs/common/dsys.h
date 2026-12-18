#ifndef DELTA_DSYS_H
#define DELTA_DSYS_H

#include <stdint.h>

/* programs/common/dsys.h — разбор системного дескриптора *.dsys
 * (композитор и связанные системные компоненты, TODO 4.3).
 *
 * .dsys — JSON-манифест одного системного пакета: описание драйвера
 * (поля формата driver_manifest.json: format/name/version/binary/type/
 * max_restarts/ring) плюс ссылка на пользовательский ELF компонента
 * (`elf`) и ABI подсистемы ввода (`abi`). Формат совместим с
 * driverpkg_parse_manifest по общим полям и дополнительно требует elf/abi.
 * Парсер не зависит от libc и тестируется на хосте (tests/test_dsys.c). */

#define DSYS_FORMAT_VERSION 1u
#define DSYS_ABI_VERSION    1u

#define DSYS_NAME_MAX    20u
#define DSYS_VERSION_MAX 16u
#define DSYS_FILE_MAX    32u
#define DSYS_TYPE_MAX    16u

typedef struct dsys_manifest {
    uint32_t format;
    uint32_t abi;
    char name[DSYS_NAME_MAX];
    char version[DSYS_VERSION_MAX];
    char binary[DSYS_FILE_MAX]; /* *.drv */
    char elf[DSYS_FILE_MAX];    /* *.elf */
    char type[DSYS_TYPE_MAX];
    uint32_t max_restarts;
    uint32_t ring;
    uint32_t dep_count;
    char deps[4][DSYS_NAME_MAX];
} dsys_manifest_t;

int dsys_parse(const char *json, unsigned len, dsys_manifest_t *out);
int dsys_name_valid(const char *name);
int dsys_file_valid(const char *name, const char *suffix, unsigned cap);

#endif /* DELTA_DSYS_H */
