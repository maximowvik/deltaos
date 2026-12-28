#ifndef METEORIT_AUDIO_CLIENT_H
#define METEORIT_AUDIO_CLIENT_H

#include "libdelta.h"
#include "meteorit_audio.h"

/* Неблокирующий клиент фоновой подсистемы meteorit-audio.
 * Отправляет событие звуковой темы через IPC и сразу возвращается:
 * декодирование и рендер выполняет отдельный поток демона
 * meteorit-audio.elf, поэтому shell и GUI-библиотеки не ждут звук. */
static inline int meteorit_audio_play_event(const char *event)
{
    char buf[METEORIT_AUDIO_EVENT_MAX];
    unsigned n = 0u;
    int pid;

    if (!event || !event[0])
        return -1;
    while (event[n] && n + 1u < (unsigned)sizeof(buf)) {
        buf[n] = event[n];
        n++;
    }
    buf[n] = '\0';
    pid = delta_find_process("meteorit-audio.elf");
    if (pid <= 0)
        return -1;
    return delta_ipc_send(pid, METEORIT_AUDIO_IPC_REQ, buf, n) == 0 ? 0 : -1;
}

#endif /* METEORIT_AUDIO_CLIENT_H */
