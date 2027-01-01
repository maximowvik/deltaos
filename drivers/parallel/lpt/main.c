/* drivers/parallel/lpt/main.c — PC parallel port (LPT1-LPT3) driver.
 *
 * Портировано из исходников Linux:
 *   drivers/char/lp.c            (LP_* статус/управление, lp_reset)
 *   drivers/parport/parport_pc.c (parport_SPP_supported, clear_epp_timeout)
 *   include/linux/lp.h           (LP_PSTROBE/LP_PSELECP/LP_PINITP)
 *   include/uapi/linux/lp.h      (LP_PBUSY/LP_PACK/LP_POUTPA/LP_PSELECD/LP_PERRORP)
 *
 * Драйвер-пакет DeltaOS: находит SPP-порт среди базовых адресов lp0-lp2
 * и выполняет lp_reset (LP_PSELECP -> LP_PSELECP|LP_PINITP).
 */
#include "driver_entry.h"
#include "libdelta.h"

#define LPT_DATA	0
#define LPT_STATUS	1
#define LPT_CONTROL	2

/* Статус (base+1), include/uapi/linux/lp.h */
#define LP_PBUSY	0x80
#define LP_PACK		0x40
#define LP_POUTPA	0x20
#define LP_PSELECD	0x10
#define LP_PERRORP	0x08

/* Управление (base+2), include/linux/lp.h */
#define LP_PSTROBE	0x01
#define LP_PAUTOFD	0x02
#define LP_PINITP	0x04
#define LP_PSELECP	0x08

/* Стандартные базы LPT (lp.c): lp0=0x3bc, lp1=0x378, lp2=0x278 */
static const unsigned g_lpt_base[] = { 0x3BCu, 0x378u, 0x278u };

static unsigned lpt_in(unsigned base, unsigned reg)
{
    int v = delta_drv_io_read(base + reg, 1);
    return (v < 0) ? 0x00u : (unsigned)(v & 0xFF);
}

static void lpt_out(unsigned base, unsigned reg, unsigned val)
{
    (void)delta_drv_io_write(base + reg, 1, val & 0xFFu);
}

/* clear_epp_timeout из parport_pc.c: сбрасывает залипший таймаут EPP,
 * иначе SPP-probe может ложно не сработать. */
static void lpt_clear_epp_timeout(unsigned base)
{
    unsigned r;

    if (!(lpt_in(base, LPT_STATUS) & 0x01u))
        return;
    (void)lpt_in(base, LPT_STATUS); /* double read у некоторых чипсетов */
    r = lpt_in(base, LPT_STATUS);
    lpt_out(base, LPT_STATUS, r | 0x01u);
    lpt_out(base, LPT_STATUS, r & 0xFEu);
    (void)lpt_in(base, LPT_STATUS);
}

/* parport_SPP_supported из parport_pc.c */
static int lpt_spp_supported(unsigned base)
{
    unsigned w, r;

    lpt_clear_epp_timeout(base);

    w = 0x0Cu; /* INIT|SELECT */
    lpt_out(base, LPT_CONTROL, w);
    r = lpt_in(base, LPT_CONTROL);
    if ((r & 0x0Fu) == w) {
        w = 0x0Eu;
        lpt_out(base, LPT_CONTROL, w);
        r = lpt_in(base, LPT_CONTROL);
        lpt_out(base, LPT_CONTROL, 0x0Cu);
        if ((r & 0x0Fu) == w)
            return 1;
    }

    /* data-регистр: ожидаем прочитанное обратно */
    w = 0xAAu;
    lpt_out(base, LPT_DATA, w);
    r = lpt_in(base, LPT_DATA);
    if (r == w) {
        w = 0x55u;
        lpt_out(base, LPT_DATA, w);
        r = lpt_in(base, LPT_DATA);
        if (r == w)
            return 1;
    }
    return 0;
}

/* lp_reset из lp.c */
static unsigned lpt_reset(unsigned base)
{
    lpt_out(base, LPT_CONTROL, LP_PSELECP);
    delta_sleep(1);
    lpt_out(base, LPT_CONTROL, LP_PSELECP | LP_PINITP);
    return lpt_in(base, LPT_STATUS);
}

static char *l_str(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static char *l_uint(char *p, unsigned v)
{
    char tmp[12];
    unsigned n = 0;
    if (!v) {
        *p++ = '0';
        return p;
    }
    while (v && n < sizeof(tmp)) {
        tmp[n++] = (char)('0' + v % 10u);
        v /= 10u;
    }
    while (n)
        *p++ = tmp[--n];
    return p;
}

static char *l_hex(char *p, unsigned v)
{
    static const char d[] = "0123456789ABCDEF";
    int shift;
    p = l_str(p, "0x");
    for (shift = 8; shift >= 0; shift -= 4)
        *p++ = d[(v >> shift) & 0xFu];
    return p;
}

static int lpt_init(unsigned arg)
{
    unsigned i;
    (void)arg;

    for (i = 0; i < sizeof(g_lpt_base) / sizeof(g_lpt_base[0]); i++) {
        unsigned base = g_lpt_base[i];
        unsigned status;
        char line[128];
        char *p;

        if (!lpt_spp_supported(base))
            continue;
        status = lpt_reset(base);
        p = line;
        p = l_str(p, "LPT: lp");
        p = l_uint(p, i);
        p = l_str(p, " base=");
        p = l_hex(p, base);
        p = l_str(p, " status=");
        p = l_hex(p, status);
        p = l_str(p, (status & LP_PERRORP) ? " ok" : " error");
        p = l_str(p, "\n");
        *p = '\0';
        delta_serial_print(line);
    }
    return 0;
}

DELTA_DRIVER_REGISTER("lpt", "1.0.0", "generic", lpt_init, 0);
