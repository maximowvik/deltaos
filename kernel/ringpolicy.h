#ifndef KERNEL_RINGPOLICY_H
#define KERNEL_RINGPOLICY_H

#include <stdint.h>

/* kernel/ringpolicy.h — логическая классификация привилегий (этап 3–4).
 *
 * На x86_64 paging различает только supervisor (CPL < 3) и user (CPL = 3),
 * поэтому ring1/ring2 здесь — логические классы, ограничиваемые матрицей
 * syscall; временно все ELF-процессы аппаратно исполняются в ring3.
 *
 *   0 — ядро;
 *   1 — системные компоненты (/system/bin/deltaos_comand_line_interpretator.elf);
 *   2 — сервисы и драйверы (/system/bin/delta-driver.elf, пакеты в
 *       /system/drivers, временно /programs/debug/testmenu.elf);
 *   3 — обычные пользовательские программы (/programs/...).
 */

#define RING_CLASS_KERNEL  0
#define RING_CLASS_SYSTEM  1
#define RING_CLASS_SERVICE 2
#define RING_CLASS_USER    3
#define RING_CLASS_MAX     3

/* Классификация образа по пути (абсолютному или относительному,
 * с префиксом тома вида "sda:/..."). Всегда возвращает 0..3. */
int ringpolicy_classify_path(const char *path);

/* Допустимое значение поля "ring" в driver_manifest.json: 1 или 2. */
int ringpolicy_manifest_ring_valid(uint32_t ring);

const char *ringpolicy_name(int ring);

/* Матрица разрешённых syscall по классу ring. driver_id > 0 — процесс
 * user-space драйвера (для него дополнительно действует usrdrv-allowlist
 * в syscall_dispatch). */
int ringpolicy_allows_syscall(int ring, int driver_id, uint32_t nr);

#endif /* KERNEL_RINGPOLICY_H */
