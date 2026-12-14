#include "status.h"
#include "version.h"
#include "rtc_format.h"
#include "drivers/video/vga.h"
#include <stdint.h>

#define STATUS_LEFT "DeltaOS " DELTA_OS_VERSION " | Kernel " DELTA_KERNEL_VERSION

/* PIT channel 2 is reserved for the status service. Its 65535-cycle mode-0
 * one-shot expires after about 55 ms. Polling avoids enabling interrupts in a
 * kernel without an IDT. Keep the PC speaker disabled while it is in use. */
#define PIT_PERIODS_PER_UPDATE 4
static unsigned periods;
static unsigned poll_divider;

static inline void out8(uint16_t port, uint8_t value)
{
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t in8(uint16_t port)
{
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void pit_arm(void)
{
    out8(0x43, 0xb0); /* channel 2, lobyte/hibyte, mode 0, binary */
    out8(0x42, 0xff);
    out8(0x42, 0xff);
}

void status_refresh(void)
{
    rtc_datetime_t now;
    char date[48];
    if (!rtc_read_datetime(&now) ||
        rtc_format_datetime(date, sizeof(date), "%d %B %Y %T", &now) < 0) {
        vga_set_status_line(STATUS_LEFT, "RTC unavailable");
        return;
    }
    vga_set_status_line(STATUS_LEFT, date);
}

void status_init(void)
{
    uint8_t control = in8(0x61);
    out8(0x61, (uint8_t)((control | 1u) & ~2u));
    pit_arm();
    periods = poll_divider = 0;
    status_refresh();
}

void status_poll(void)
{
    /* The keyboard is polled more often than the timer. A completed one-shot
     * stays asserted until rearmed, so a busy command cannot lose the event. */
    if (++poll_divider < 256) return;
    poll_divider = 0;
    if (!(in8(0x61) & 0x20)) return;
    pit_arm();
    if (++periods >= PIT_PERIODS_PER_UPDATE) {
        periods = 0;
        status_refresh();
    }
}
