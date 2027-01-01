/* pl_mpeg_impl.c — реализация pl_mpeg (MPEG-1 video, MP2 audio, MPEG-PS).
 * Вынесена в отдельную единицу трансляции, чтобы декодер подключался
 * только сервисом meteorit-audio-decoder.elf. */
#define PLM_NO_STDIO
#define PL_MPEG_IMPLEMENTATION
#include <stddef.h>
#include "pl_mpeg.h"
