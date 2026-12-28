#ifndef KERNEL_INPUT_H
#define KERNEL_INPUT_H

#include <stdint.h>

#include "syscall.h"

/* kernel/input.h — ядро подсистемы ввода DeltaOS (TODO 4.3.1).
 *
 * evdev-подобный слой: устройства (/dev/input/eventN) отдают
 * struct sys_input_event (time_ms, type, code, value). Реальные
 * устройства (клавиатура PS/2+USB, мышь PS/2) опрашиваются при чтении,
 * виртуальные (touch и тестовые multi-seat устройства) принимают
 * инъекции событий через SYS_INPUT_INJECT. Пользовательская обработка
 * (key mapping, маршрутизация, IME) находится в programs/common/dinput.c. */

#define INPUT_MAX_DEVICES 6u
/* 9.6.4: кольцо вмещает всплеск до 32 клавиш (PS/2 synth: 4 evdev
 * записи на клавишу) без потерь при опросе раз в 1 мс; 128×16×6
 * устройств укладывается в лимит BSS ядра 0x9F000. */
#define INPUT_QUEUE_SIZE  128u

void input_init(void);

int input_device_count(void);
int input_device_info(unsigned index, struct sys_input_dev_info *out);
int input_read(unsigned index, struct sys_input_event *buf, unsigned max_events);
/* L0.6: опросить устройства и проверить, есть ли готовые события ввода. */
int input_has_pending(void);
/* L1.5: опросить все устройства (вызывается из таймера для событийного
 * пробуждения waiters по вводу). Возвращает 1, если есть готовые события. */
int input_poll_devices(void);
int input_inject(unsigned index, uint32_t type, uint32_t code, int32_t value);
int input_device_create(const char *name, uint32_t type, uint32_t seat);
int input_device_destroy(unsigned index);

/* Перевод кода клавиши DeltaOS (ASCII/KEY_*) в evdev keycode. */
uint32_t input_keycode_from_delta(int key);

/* Inject a relative pointer report from an external HID driver. */
void input_usb_mouse_event(int dx, int dy, unsigned buttons, int wheel);
/* Inject an absolute pointer report (USB tablet): x,y in 0..32767. */
void input_usb_mouse_abs_event(int x, int y, unsigned buttons, int wheel);

#endif /* KERNEL_INPUT_H */
