/* kernel/cpu.c — CPUID и модель процессора (сводка при старте). */

#include <stddef.h>

#include "cpu.h"

static void copy_text(char *dst, uint32_t size, const char *src, uint32_t len)
{
    uint32_t i;

    if (size == 0)
        return;
    if (len >= size)
        len = size - 1;
    for (i = 0; i < len && src[i]; i++)
        dst[i] = src[i];
    dst[i] = '\0';
}

#if defined(__i386__) || defined(__x86_64__)

static void cpuid(uint32_t leaf, uint32_t *a, uint32_t *b,
                  uint32_t *c, uint32_t *d)
{
    __asm__ volatile("cpuid"
                     : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
                     : "a"(leaf), "c"(0));
}

static int cpu_has_cpuid(void)
{
    unsigned long before;
    unsigned long after;

    __asm__ volatile("pushfq\n\t"
                     "popq %0\n\t"
                     "movq %0, %1\n\t"
                     "xorq $0x200000, %1\n\t"
                     "pushq %1\n\t"
                     "popfq\n\t"
                     "pushfq\n\t"
                     "popq %1\n\t"
                     "pushq %0\n\t"
                     "popfq"
                     : "=&r"(before), "=&r"(after)
                     :
                     : "cc", "memory");
    return (int)((before ^ after) & 0x200000UL);
}

#endif

int cpu_has_pcid(void)
{
#if defined(__i386__) || defined(__x86_64__)
    uint32_t a, b, c, d;

    if (!cpu_has_cpuid())
        return 0;
    cpuid(0, &a, &b, &c, &d);
    if (a < 1u)
        return 0;
    cpuid(1, &a, &b, &c, &d);
    return (c & (1u << 17)) != 0u;
#else
    return 0;
#endif
}

int cpu_has_nx(void)
{
#if defined(__i386__) || defined(__x86_64__)
    uint32_t a, b, c, d;

    if (!cpu_has_cpuid())
        return 0;
    cpuid(0x80000000u, &a, &b, &c, &d);
    if (a < 0x80000001u)
        return 0;
    cpuid(0x80000001u, &a, &b, &c, &d);
    return (d & (1u << 20)) != 0u;
#else
    return 0;
#endif
}

int cpu_has_mtrr(void)
{
#if defined(__i386__) || defined(__x86_64__)
    uint32_t a, b, c, d;

    if (!cpu_has_cpuid())
        return 0;
    cpuid(0, &a, &b, &c, &d);
    if (a < 1u)
        return 0;
    cpuid(1, &a, &b, &c, &d);
    return (d & (1u << 12)) != 0u;
#else
    return 0;
#endif
}

int cpu_has_pat(void)
{
#if defined(__i386__) || defined(__x86_64__)
    uint32_t a, b, c, d;

    if (!cpu_has_cpuid())
        return 0;
    cpuid(0, &a, &b, &c, &d);
    if (a < 1u)
        return 0;
    cpuid(1, &a, &b, &c, &d);
    return (d & (1u << 16)) != 0u;
#else
    return 0;
#endif
}

uint32_t cpu_phys_addr_bits(void)
{
#if defined(__i386__) || defined(__x86_64__)
    uint32_t a, b, c, d;

    if (!cpu_has_cpuid())
        return 32u;
    cpuid(0x80000000u, &a, &b, &c, &d);
    if (a >= 0x80000008u) {
        cpuid(0x80000008u, &a, &b, &c, &d);
        if ((a & 0xFFu) >= 32u && (a & 0xFFu) <= 52u)
            return a & 0xFFu;
    }
    return 36u;
#else
    return 32u;
#endif
}

void cpu_name(char *buf, uint32_t size)
{
    if (!buf || size == 0)
        return;
    buf[0] = '\0';

#if defined(__i386__) || defined(__x86_64__)
    {
        uint32_t a, b, c, d;
        uint32_t max_ext = 0;
        char brand[49];

        if (!cpu_has_cpuid()) {
            copy_text(buf, size, "i386-compatible", 15);
            return;
        }

        cpuid(0x80000000u, &max_ext, &b, &c, &d);
        if (max_ext >= 0x80000004u) {
            uint32_t leaf;
            uint32_t i;

            for (leaf = 0; leaf < 3; leaf++) {
                cpuid(0x80000002u + leaf, &a, &b, &c, &d);
                brand[leaf * 16 + 0] = (char)(a & 0xFF);
                brand[leaf * 16 + 1] = (char)((a >> 8) & 0xFF);
                brand[leaf * 16 + 2] = (char)((a >> 16) & 0xFF);
                brand[leaf * 16 + 3] = (char)((a >> 24) & 0xFF);
                brand[leaf * 16 + 4] = (char)(b & 0xFF);
                brand[leaf * 16 + 5] = (char)((b >> 8) & 0xFF);
                brand[leaf * 16 + 6] = (char)((b >> 16) & 0xFF);
                brand[leaf * 16 + 7] = (char)((b >> 24) & 0xFF);
                brand[leaf * 16 + 8] = (char)(c & 0xFF);
                brand[leaf * 16 + 9] = (char)((c >> 8) & 0xFF);
                brand[leaf * 16 + 10] = (char)((c >> 16) & 0xFF);
                brand[leaf * 16 + 11] = (char)((c >> 24) & 0xFF);
                brand[leaf * 16 + 12] = (char)(d & 0xFF);
                brand[leaf * 16 + 13] = (char)((d >> 8) & 0xFF);
                brand[leaf * 16 + 14] = (char)((d >> 16) & 0xFF);
                brand[leaf * 16 + 15] = (char)((d >> 24) & 0xFF);
            }
            brand[48] = '\0';
            i = 0;
            while (i < 48 && brand[i] == ' ')
                i++;
            if (brand[i]) {
                copy_text(buf, size, brand + i, 48 - i);
                return;
            }
        }

        cpuid(0, &a, &b, &c, &d);
        {
            char vendor[13];
            vendor[0] = (char)(b & 0xFF);
            vendor[1] = (char)((b >> 8) & 0xFF);
            vendor[2] = (char)((b >> 16) & 0xFF);
            vendor[3] = (char)((b >> 24) & 0xFF);
            vendor[4] = (char)(d & 0xFF);
            vendor[5] = (char)((d >> 8) & 0xFF);
            vendor[6] = (char)((d >> 16) & 0xFF);
            vendor[7] = (char)((d >> 24) & 0xFF);
            vendor[8] = (char)(c & 0xFF);
            vendor[9] = (char)((c >> 8) & 0xFF);
            vendor[10] = (char)((c >> 16) & 0xFF);
            vendor[11] = (char)((c >> 24) & 0xFF);
            vendor[12] = '\0';
            copy_text(buf, size, vendor, 12);
            return;
        }
    }
#else
    copy_text(buf, size, "unknown", 7);
#endif
}
