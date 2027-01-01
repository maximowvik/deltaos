# Пункт 10.1.1 — версионированный протокол client ↔ meteoritd

Документ описывает, как клиентская библиотека libmeteorit общается с
сервером графической подсистемы meteoritd. **Wire-протокол** — это формат
байтов, которыми обмениваются две программы через IPC (межпроцессное
взаимодействие). Для новичка важно понимать: сначала идёт заголовок с
версией и операцией, затем — данные; формат версионируется, чтобы новые
поля можно было добавлять, не ломая старых клиентов.

Реализация: `system/meteorit/include/meteorit/wire.h`,
`system/meteoritd/meteoritd_ipc.{h,c}`, `programs/meteoritd/main.c`,
`system/meteoritd/meteoritd_policy.c`, клиентские обёртки в
`system/meteorit/src/meteorit_client.{h,c}` и `meteorit.c`.

## Wire v2 (новые расширяемые данные)

- Сигнатура (магия) формата: `METEORIT_WIRE_MAGIC = 0x4D445632`
  (`"MDV2"`), версия `METEORIT_WIRE_VERSION = 2`.
- Заголовок занимает 48 байт и содержит поля `version`, `kind`, `op`,
  `flags`, `size` (полный размер сообщения), `seq`, `pid`, `status`,
  `generation`, `handle_id/handle_gen`, `attr_count`.
- Атрибуты: до 12 записей
  `meteorit_wire_attr_t {uint16_t tag; uint16_t size; uint32_t value;
  uint32_t value_hi;}`; поле `size` равно 4 или 8. Атрибут — это пара
  «тег (что за значение) + значение», поэтому набор параметров можно
  расширять без изменения заголовка.
- Явная схема сообщений:
  - `METEORIT_WIRE_OP_ABI_INFO = 0x1001`: запрос — 0 атрибутов; ответ —
    ровно 4 атрибута `ABI_VERSION`, `WIRE_VERSION`, `BACKEND_VERSION`, `FEATURES`.
  - `METEORIT_WIRE_OP_STATS = 0x1002`: запрос — 1 атрибут `STATS_PAGE`;
    ответ — ровно 6 атрибутов `STAT0..STAT5`.
  - Неизвестный тег, неверное число атрибутов, неверный размер или
    неполная схема отвергаются функциями `meteorit_wire_schema_valid` и
    decode/encode.
- `METEORIT_WIRE_MAX_SIZE = 48 + 12*12 = 192` байта (это укладывается в
  предел сообщения `IPC_MSG_MAX=512`).

## Legacy v[6] и shim

**Legacy** означает старый формат, который ещё поддерживается ради
совместимости. **Shim** (прослойка) переводит старый формат в новый вызов
для общего обработчика.

- Старый формат `MDIP` (`MD_IPC_MAGIC`, `MD_IPC_VERSION=3`, 56+damage)
  остаётся для существующих клиентов и операций; `v[6]` больше не
  используется для новых расширяемых данных.
- `md_ipc_decode_any` сначала распознаёт `MDV2`, иначе декодирует legacy;
  `md_ipc_decode_v2` переводит v2-атрибуты в `v[0..N]` только для
  ABI_INFO/STATS_V2, после чего работает общий policy/handler (политика
  доступа и обработчик операции).
- `md_ipc_recv_msg_from` принимает сообщения от 4 байт (v2 ABI_INFO — 48
  байт) и вызывает `md_ipc_decode_any`; `md_ipc_send_msg` выбирает
  v2-кодирование, если `m->wire_version == 2`, иначе отправляет legacy.
- `md_ipc_reply` сохраняет `wire_version` запроса, поэтому ответ на
  v2-запрос уходит с атрибутами v2 и проходит проверку схемы.
- `meteorit_init` вызывает `meteorit_display_abi_info` (v2 ABI_INFO);
  при ошибке или старом сервере остаётся `wire_version=3` (legacy v[6]),
  и запуск не ломается.

## Тесты

Тест `tests/test_abi.c` проверяет:

- v2 ABI request/response roundtrip (запрос-ответ в обе стороны) и таблицу
  атрибутов;
- отказ при неизвестном теге и неполной схеме;
- v2 stats request/response;
- legacy `md_ipc_encode/decode` (v[6]) и shim `md_ipc_decode_any`;
- `md_ipc_encode_v2`/`md_ipc_decode_v2` для ABI_INFO и STATS_V2.
