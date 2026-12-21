#include "rescue.h"
#include "../boot/bootinfo.h"

static int g_rescue;

static int rescue_is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\0';
}

static int rescue_token(const char *s, const char *word)
{
    unsigned i;
    while (s && *s) {
        while (*s && rescue_is_space(*s))
            s++;
        if (!*s)
            break;
        i = 0;
        while (*s && !rescue_is_space(*s) && word[i] && *s == word[i]) {
            s++;
            i++;
        }
        if (word[i] == '\0') {
            if (rescue_is_space(*s) || *s == '=')
                return 1;
        }
        while (*s && !rescue_is_space(*s))
            s++;
    }
    return 0;
}

void rescue_init(void)
{
    const boot_info_t *bi = (const boot_info_t *)(uintptr_t)BOOT_INFO_ADDR;
    char buf[192];
    unsigned i = 0;

    g_rescue = 0;
    if (!bi || bi->magic != BOOTINFO_MAGIC || bi->cmdline_ptr == 0u)
        return;
    if (bi->cmdline_ptr < 0x1000u || bi->cmdline_ptr >= 0x100000u)
        return;
    {
        const char *cmd = (const char *)(uintptr_t)bi->cmdline_ptr;
        while (i + 1u < sizeof(buf) && cmd[i]) {
            buf[i] = cmd[i];
            i++;
        }
        buf[i] = '\0';
    }
    if (rescue_token(buf, "rescue") || rescue_token(buf, "delta.rescue"))
        g_rescue = 1;
}

int rescue_enabled(void)
{
    return g_rescue;
}
