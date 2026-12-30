#ifndef DELTA_AMD_CHIPSET_COMMON_H
#define DELTA_AMD_CHIPSET_COMMON_H

#include <stdint.h>

/* Общие helper-функции форматирования для AMD chipset-драйверов
 * (drivers/chipset/amd-host, amd-lpc, amd-smbus). Header-only, без
 * зависимостей от HAL: драйверы сами включают libdelta.h. */

#define AMD_CHIPSET_VENDOR 0x1022u

static inline char *amd_str(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static inline char *amd_uint(char *p, unsigned value)
{
    char tmp[12];
    unsigned n = 0;

    if (value == 0u) {
        *p++ = '0';
        return p;
    }
    while (value && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + value % 10u);
        value /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

static inline char *amd_hex32(char *p, uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";
    int shift;
    for (shift = 28; shift >= 0; shift -= 4)
        *p++ = digits[(value >> shift) & 0xFu];
    return p;
}

static inline char *amd_pci_bdf(char *p, unsigned packed)
{
    p = amd_uint(p, (packed >> 16) & 0xFFu);
    *p++ = ':';
    p = amd_uint(p, (packed >> 8) & 0x1Fu);
    *p++ = '.';
    p = amd_uint(p, packed & 7u);
    return p;
}

#endif /* DELTA_AMD_CHIPSET_COMMON_H */
