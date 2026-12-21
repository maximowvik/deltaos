#ifndef DELTA_RESCUE_H
#define DELTA_RESCUE_H

/* Rescue-режим ядра: разрешает локальный VGA/framebuffer fallback-вывод.
 * Включается флагом `rescue` (или `rescue=1`) в boot cmdline; без него
 * аварийный вывод при недоступном DRM направляется только в COM1. */
void rescue_init(void);
int rescue_enabled(void);

#endif
