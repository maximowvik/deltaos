#include "status.h"
#include "version.h"
#include "rtc_format.h"
#include "drivers/video/vga.h"
#include "timer.h"
#include <stdint.h>

#define STATUS_LEFT "DeltaOS " DELTA_OS_VERSION " | Kernel " DELTA_KERNEL_VERSION
#define STATUS_HZ_MIN 24u
#define STATUS_HZ_MAX 144u

/* PIT channel 0 тикает с частотой 1000 Гц (IRQ0). Кадровый аккумулятор
 * выдаёт статус/UI с заданной частотой (по умолчанию 60 Гц), синхронно с
 * монитором, без программирования PIT-канала 2. */
static unsigned refresh_hz = STATUS_REFRESH_HZ;
static uint32_t last_tick;
static uint32_t frame_accum;
static uint32_t second_accum;
static uint32_t frame_count;
static int frame_clock_ready;

static unsigned status_clamp_hz(unsigned hz)
{
    if (hz == 0u)
        return STATUS_REFRESH_HZ;
    if (hz < STATUS_HZ_MIN)
        return STATUS_HZ_MIN;
    if (hz > STATUS_HZ_MAX)
        return STATUS_HZ_MAX;
    return hz;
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
    refresh_hz = STATUS_REFRESH_HZ;
    last_tick = timer_get_ticks();
    frame_accum = 0;
    second_accum = 0;
    frame_count = 0;
    frame_clock_ready = 1;
    status_refresh();
}

void status_poll(void)
{
    uint32_t now;
    uint32_t delta;

    if (!frame_clock_ready) {
        last_tick = timer_get_ticks();
        frame_accum = 0;
        frame_clock_ready = 1;
        return;
    }
    now = timer_get_ticks();
    delta = now - last_tick;
    if (delta == 0u)
        return;
    last_tick = now;
    /* После долгой синхронной команды не догоняем сотни кадров, а
     * показываем один свежий кадр. */
    if (delta > 200u)
        delta = 200u;
    frame_accum += delta * refresh_hz;
    second_accum += delta;
    if (second_accum >= 1000u) {
        second_accum %= 1000u;
        status_refresh();
    }
    if (frame_accum < 1000u)
        return;
    frame_accum %= 1000u;
    frame_count++;
}

unsigned status_refresh_hz(void)
{
    return refresh_hz;
}

unsigned status_set_refresh_hz(unsigned hz)
{
    refresh_hz = status_clamp_hz(hz);
    frame_accum = 0;
    second_accum = 0;
    last_tick = timer_get_ticks();
    return refresh_hz;
}

uint32_t status_frame_count(void)
{
    return frame_count;
}
