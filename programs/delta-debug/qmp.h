#ifndef DELTA_DEBUG_QMP_H
#define DELTA_DEBUG_QMP_H

#include <stdint.h>

/* QMP (QEMU Machine Protocol) поверх serial/COM1.
 *
 * Запускается из delta_main() при первом аргументе "qmp".
 * Сервисный цикл: greeting -> qmp_capabilities -> execute -> ответ.
 * Протокол (JSON построчно, \n-чередование):
 *   сервер -> {"QMP":{"version":{"major":1,"minor":0,"micro":0},"capabilities":["qmp_capabilities"]}}\n
 *   клиент -> {"execute":"qmp_capabilities"}\n
 *   сервер -> {"return":{}}\n
 *   клиент -> {"execute":"cmd-name","arguments":{...}}\n
 *   сервер -> {"return":"<output>"}\n | {"error":{"class":"CommandError","desc":"<desc>"}}\n
 *
 * Команды выполняются через execute_line() как CLI (через функцию
 * dbg_qmp_execute()), JSON используется только как транспортный слой.
 */
void qmp_service_loop(void);

#endif /* DELTA_DEBUG_QMP_H */
