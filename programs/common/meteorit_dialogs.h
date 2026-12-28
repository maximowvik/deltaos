#ifndef DELTA_METEORIT_DIALOGS_H
#define DELTA_METEORIT_DIALOGS_H

#include <stdint.h>

/* Программный интерфейс модуля meteorit-wm-dialogs.elf.
 *
 * Диалог можно вызвать двумя способами:
 *  1) как обычную программу, передав макет в аргументах:
 *       /programs/meteorit-wm-dialogs.elf "title=...;text=...;button=OK"
 *  2) через IPC: отправить md_dialog_request_t типом MD_DIALOG_IPC_REQ
 *     процессу meteorit-wm-dialogs.elf и принять md_dialog_response_t
 *     типом MD_DIALOG_IPC_RESP (ответ также приходит на reply_pid, если он
 *     задан).
 *
 * Формат макета: пары key=value, разделённые ';' или '\n':
 *   title=Заголовок окна
 *   icon=/system/resources/icons/Information.png  (или короткое имя)
 *   text=Текст сообщения (можно несколько раз — строки склеиваются)
 *   field=Подпись|значение по умолчанию   (поле ввода, до 4 штук)
 *   button=OK                               (кнопка, до 6 штук)
 *   kind=info|warning|error|question        (иконка по умолчанию)
 *   width=440; height=220                   (размер окна)
 *   modal=1                                 (0 — немодальное окно)
 *   result=/tmp/dialog.txt                  (файл с результатом)
 * Кнопка по умолчанию — OK. */
#define MD_DIALOG_MAGIC        0x444C4700u
#define MD_DIALOG_IPC_REQ      0x444C4701u
#define MD_DIALOG_IPC_RESP     0x444C4702u
#define MD_DIALOG_LAYOUT_MAX   400u
#define MD_DIALOG_FIELDS_MAX   4u
#define MD_DIALOG_FIELD_MAX    64u

typedef struct md_dialog_request {
    uint32_t magic;
    uint32_t seq;
    int32_t reply_pid;
    uint32_t flags;
    char layout[MD_DIALOG_LAYOUT_MAX];
} md_dialog_request_t;

typedef struct md_dialog_response {
    uint32_t magic;
    uint32_t seq;
    int32_t button;       /* индекс нажатой кнопки; -1 — окно закрыто */
    uint32_t field_count;
    char fields[MD_DIALOG_FIELDS_MAX][MD_DIALOG_FIELD_MAX];
} md_dialog_response_t;

#endif /* DELTA_METEORIT_DIALOGS_H */
