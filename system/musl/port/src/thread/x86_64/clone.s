/* DeltaOS: __clone(func, stack, flags, arg, ptid, tls, ctid)
 * Пробрасываем аргументы без изменений в C-мост __deltaos_clone,
 * который использует kernel SYS_THREAD_CREATE (65). */
.text
.global __clone
.hidden __clone
.type __clone,@function
__clone:
	jmp __deltaos_clone
