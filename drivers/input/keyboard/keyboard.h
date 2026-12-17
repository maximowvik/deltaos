#ifndef DRIVERS_INPUT_KEYBOARD_KEYBOARD_H
#define DRIVERS_INPUT_KEYBOARD_KEYBOARD_H

#include <stdint.h>

#define KBD_MAX_DRIVERS 4
#define KBD_BUF_SIZE    256

/* Реестр драйверов */
typedef struct keyboard_driver {
    const char *name;
    int (*init)(void);
    void (*enable)(void);
    char (*poll)(void);
} keyboard_driver_t;

void keyboard_register(const keyboard_driver_t *drv);

/* Общий буфер символов */
void keyboard_push_char(char c);
int  keyboard_has_char(void);
char keyboard_getchar(void);
void keyboard_flush(void);

/* Состояние модификаторов */
void keyboard_set_modifiers(int shift, int ctrl, int caps);
int  keyboard_is_shift_down(void);
int  keyboard_is_ctrl_down(void);
int  keyboard_is_caps_lock(void);

/* Unified event API: PS/2 first (it is always present) and USB HID
 * boot keyboard as an additional source. KEY_* codes and mods match
 * ps2.h. */
int  keyboard_poll_key(void);
unsigned keyboard_key_mods(void);
/* Внешний USB-драйвер доставляет уже раскодированные события. */
void keyboard_inject_key(int key, unsigned mods);
int  keyboard_is_num_lock(void);
void keyboard_set_num_lock(int on);
void keyboard_toggle_num_lock(void);

/* Публичный API */
int  keyboard_init(void);
void keyboard_enable(void);
void keyboard_disable(void);

#endif