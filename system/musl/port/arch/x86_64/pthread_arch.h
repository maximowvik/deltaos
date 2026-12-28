/* DeltaOS x86_64 thread pointer: без FS-сегмента (arch_prctl в DeltaOS
 * отсутствует). Каждый поток хранит TP в своём TLS-слоте ядра (ключ 15);
 * __deltaos_tp — только аварийный fallback для главного потока. */
#ifndef _DELTAOS_PTHREAD_ARCH_H
#define _DELTAOS_PTHREAD_ARCH_H

#include <stdint.h>

extern volatile uintptr_t __deltaos_tp;
extern uintptr_t __deltaos_get_tp(void);
extern int __deltaos_set_tp(uintptr_t tp);

static inline uintptr_t __get_tp(void)
{
    return __deltaos_get_tp();
}

#define MC_PC gregs[REG_RIP]

#endif
