#ifndef DELTA_DEBUG_PROTO_H
#define DELTA_DEBUG_PROTO_H

/* DeltaIPC-протокол сервиса delta-debug.elf: команда — текстовый массив,
 * ответ — текст в DELTA_DEBUG_IPC_RESP отправителю. Константы дублируются
 * в kernel/shell.c (алиас команды delta-debug). */
#define DELTA_DEBUG_IPC_CMD  0x44424743u /* 'DBGC' */
#define DELTA_DEBUG_IPC_RESP 0x44424752u /* 'DBGR' */

#endif /* DELTA_DEBUG_PROTO_H */
