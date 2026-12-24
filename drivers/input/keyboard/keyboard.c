#include "keyboard.h"
#include "ps2.h"
#include "drivers/usb/usb.h"

/* ---- Единый поток событий (PS/2 + USB) --------------------- */

static unsigned g_event_mods;
static volatile int g_num_lock = 0;

#define KBD_EXT_QUEUE_SIZE 128
static struct {
    int key;
    unsigned mods;
} g_extq[KBD_EXT_QUEUE_SIZE];
static volatile unsigned g_extq_head, g_extq_tail, g_extq_count;

void keyboard_inject_key(int key, unsigned mods)
{
    if (key <= 0 || g_extq_count >= KBD_EXT_QUEUE_SIZE)
        return;
    g_extq[g_extq_tail].key = key;
    g_extq[g_extq_tail].mods = mods;
    g_extq_tail = (g_extq_tail + 1) % KBD_EXT_QUEUE_SIZE;
    g_extq_count++;
}

static int keyboard_ext_pop(int *key, unsigned *mods)
{
    if (g_extq_count == 0)
        return 0;
    if (key)
        *key = g_extq[g_extq_head].key;
    if (mods)
        *mods = g_extq[g_extq_head].mods;
    g_extq_head = (g_extq_head + 1) % KBD_EXT_QUEUE_SIZE;
    g_extq_count--;
    return 1;
}

int keyboard_poll_key(void)
{
    int key;
    unsigned mods;

    if (keyboard_ext_pop(&key, &mods)) {
        g_event_mods = mods;
        return key;
    }
    if (usb_keyboard_poll_key(&key, &mods)) {
        g_event_mods = mods;
        return key;
    }
    key = ps2_poll_key();
    if (key)
        g_event_mods = ps2_key_mods();
    return key;
}

unsigned keyboard_key_mods(void)
{
    return g_event_mods;
}

int keyboard_is_num_lock(void)
{
    return g_num_lock;
}

void keyboard_set_num_lock(int on)
{
    g_num_lock = on ? 1 : 0;
}

void keyboard_toggle_num_lock(void)
{
    g_num_lock = !g_num_lock;
}

/* ---- Реестр драйверов -------------------------------------- */

static const keyboard_driver_t *g_drivers[KBD_MAX_DRIVERS];
static int g_driver_count = 0;

void keyboard_register(const keyboard_driver_t *drv)
{
    if (!drv || g_driver_count >= KBD_MAX_DRIVERS)
        return;
    g_drivers[g_driver_count++] = drv;
}

/* ---- Общий буфер символов ---------------------------------- */

static char g_buf[KBD_BUF_SIZE];
static volatile int g_head = 0;
static volatile int g_tail = 0;

void keyboard_push_char(char c)
{
    int next = (g_head + 1) % KBD_BUF_SIZE;
    if (next != g_tail)
    {
        g_buf[g_head] = c;
        g_head = next;
    }
}

/* ---- Состояние модификаторов ------------------------------- */
static volatile int g_shift = 0;
static volatile int g_ctrl = 0;
static volatile int g_caps = 0;

/* Каждый драйвер вызывает это когда меняется состояние модификаторов */
void keyboard_set_modifiers(int shift, int ctrl, int caps)
{
    g_shift = shift;
    g_ctrl = ctrl;
    g_caps = caps;
}

/* ---- Публичный API ----------------------------------------- */

int keyboard_init(void)
{
    return 1; /* polling model: nothing to init */
}

void keyboard_enable(void)
{
}

void keyboard_disable(void)
{
}

int keyboard_has_char(void)
{
    return (g_head != g_tail);
}

char keyboard_getchar(void)
{
    if (g_head == g_tail)
        return -1;

    char c = g_buf[g_tail];
    g_tail = (g_tail + 1) % KBD_BUF_SIZE;
    return c;
}

void keyboard_flush(void)
{
    g_head = g_tail = 0;
}

int keyboard_is_shift_down(void) { return g_shift; }
int keyboard_is_ctrl_down(void) { return g_ctrl; }
int keyboard_is_caps_lock(void) { return g_caps; }
