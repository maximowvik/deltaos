/* DeltaOS: thread pointer хранится в per-thread TLS-слоте ядра (ключ 15).
 * C-реализация __deltaos_set_tp делает SYS_TLS_SET и fallback в
 * __deltaos_tp при отсутствии потока в таблице ядра. */
.text
.global __set_thread_area
.hidden __set_thread_area
.type __set_thread_area,@function
__set_thread_area:
	jmp __deltaos_set_tp
