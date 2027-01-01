/* drivers/serial/uart-8250/main.c — NS8250/16550 UART (COM1-COM4) driver.
 *
 * Портировано из исходников Linux:
 *   drivers/tty/serial/8250/8250_port.c   (autoconfig, set_divisor)
 *   drivers/tty/serial/8250/8250_core.c   (legacy COM ports)
 *   include/uapi/linux/serial_reg.h       (регистры/биты 8250)
 *
 * Драйвер-пакет DeltaOS: регистрирует COM1..COM4 и настраивает их на
 * 115200 8N1 (uartclk 1.8432 МГц -> divisor = 1).
 */
#include "driver_entry.h"
#include "libdelta.h"

/* Регистры 8250 (смещения от базы порта, serial_reg.h) */
#define UART_RX		0
#define UART_TX		0
#define UART_IER	1
#define UART_IIR	2
#define UART_FCR	2
#define UART_LCR	3
#define UART_MCR	4
#define UART_LSR	5
#define UART_MSR	6
#define UART_SCR	7

#define UART_IER_ALL_INTR	0x0F /* RDI|THRI|RLSI|MSI */
#define UART_LCR_DLAB		0x80
#define UART_LCR_WLEN8		0x03
#define UART_LCR_CONF_MODE_B	0xBF
#define UART_MCR_LOOP		0x10
#define UART_MCR_OUT2		0x08
#define UART_MCR_RTS		0x02
#define UART_MCR_DTR		0x01
#define UART_FCR_ENABLE_FIFO	0x01
#define UART_FCR_CLEAR_RCVR	0x02
#define UART_FCR_CLEAR_XMIT	0x04
#define UART_IIR_FIFO_ENABLED	0xC0

/* Стандартные legacy COM-порты (8250_core.c) */
static const unsigned g_com_base[] = { 0x3F8u, 0x2F8u, 0x3E8u, 0x2E8u };

static unsigned uart_in(unsigned base, unsigned reg)
{
    int v = delta_drv_io_read(base + reg, 1);
    return (v < 0) ? 0xFFu : (unsigned)(v & 0xFF);
}

static void uart_out(unsigned base, unsigned reg, unsigned val)
{
    (void)delta_drv_io_write(base + reg, 1, val & 0xFFu);
}

/* autoconfig из 8250_port.c: проверка существования через IER.
 * Возвращает тип UART (строка) или 0, если порта нет. */
static const char *uart_probe(unsigned base)
{
    unsigned scratch = uart_in(base, UART_IER);
    unsigned s2, s3, save_lcr, fifo;

    uart_out(base, UART_IER, 0);
    /* Linux пишет 0xff в POST-порт 0x80 против «плавающей» ISA-шины */
    (void)delta_drv_io_write(0x80u, 1, 0xFFu);
    s2 = uart_in(base, UART_IER) & UART_IER_ALL_INTR;
    uart_out(base, UART_IER, UART_IER_ALL_INTR);
    (void)delta_drv_io_write(0x80u, 1, 0x00u);
    s3 = uart_in(base, UART_IER) & UART_IER_ALL_INTR;
    uart_out(base, UART_IER, scratch);
    if (s2 != 0u || s3 != UART_IER_ALL_INTR)
        return 0;

    /* Определение FIFO/типа по IIR после включения FCR (16550A/16750) */
    save_lcr = uart_in(base, UART_LCR);
    uart_out(base, UART_LCR, UART_LCR_CONF_MODE_B);
    uart_out(base, 2u, 0x00u); /* EFR = 0 */
    uart_out(base, UART_LCR, 0x00u);
    uart_out(base, UART_FCR, UART_FCR_ENABLE_FIFO);
    fifo = uart_in(base, UART_IIR) & UART_IIR_FIFO_ENABLED;
    uart_out(base, UART_LCR, save_lcr);

    switch (fifo) {
    case 0x00u: return "8250";
    case 0x80u: return "16550";
    case 0xC0u: return "16550A";
    case 0xE0u: return "16750";
    default:    return "unknown";
    }
}

/* Настройка: 115200 8N1, FIFO on (uartclk 1.8432MHz -> divisor 1) */
static void uart_configure(unsigned base)
{
    uart_out(base, UART_IER, 0x00u);
    uart_out(base, UART_LCR, UART_LCR_DLAB | UART_LCR_WLEN8);
    uart_out(base, 0u, 0x01u); /* DLL */
    uart_out(base, 1u, 0x00u); /* DLM */
    uart_out(base, UART_LCR, UART_LCR_WLEN8); /* 8N1 */
    uart_out(base, UART_FCR,
             UART_FCR_ENABLE_FIFO | UART_FCR_CLEAR_RCVR |
             UART_FCR_CLEAR_XMIT);
    uart_out(base, UART_MCR, UART_MCR_OUT2 | UART_MCR_RTS | UART_MCR_DTR);
}

static char *u_str(char *p, const char *s)
{
    while (s && *s)
        *p++ = *s++;
    return p;
}

static char *u_uint(char *p, unsigned v)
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

static char *u_hex(unsigned v, char *p)
{
    static const char d[] = "0123456789ABCDEF";
    int shift;
    p = u_str(p, "0x");
    for (shift = 12; shift >= 0; shift -= 4)
        *p++ = d[(v >> shift) & 0xFu];
    return p;
}

static int uart8250_init(unsigned arg)
{
    unsigned i;
    (void)arg;

    for (i = 0; i < sizeof(g_com_base) / sizeof(g_com_base[0]); i++) {
        unsigned base = g_com_base[i];
        const char *type = uart_probe(base);
        if (!type)
            continue;
        uart_configure(base);
        {
            char line[128];
            char *p = line;
            p = u_str(p, "UART-8250: COM");
            p = u_uint(p, i + 1u);
            p = u_str(p, " base=");
            p = u_hex(base, p);
            p = u_str(p, " type=");
            p = u_str(p, type);
            p = u_str(p, " 115200 8N1\n");
            *p = '\0';
            delta_serial_print(line);
        }
    }
    return 0;
}

DELTA_DRIVER_REGISTER("uart-8250", "1.0.0", "generic", uart8250_init, 0);
