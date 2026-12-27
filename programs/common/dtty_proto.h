/* dtty_proto.h — минимальный протокол DeltaTerminal <-> deltaos_comand_line_interpretator.elf (DeltaIPC mailbox).
 * DeltaTerminal владеет вводом/выводом и prompt; deltaos_comand_line_interpretator.elf — только обработчик строк. */
#ifndef DTTY_PROTO_H
#define DTTY_PROTO_H

#define DTTY_IPC_CMD      0x44545401u /* данные: фрагмент строки команды */
#define DTTY_IPC_DONE     0x44545402u /* данные: int32_t status выполнения */
#define DTTY_CMD_MAX      512u
#define DTTY_CHUNK_DATA   63u         /* + NUL на последнем фрагменте <= 64 */

#endif
