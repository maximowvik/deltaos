/* DeltaOS: __unmapself(base, size) -> munmap, затем SYS_THREAD_EXIT(0).
 * Идентификатор 66 — завершение именно текущего потока. */
.text
.global __unmapself
.hidden __unmapself
.type __unmapself,@function
__unmapself:
	movl $116, %eax       /* SYS_MUNMAP */
	syscall
	xor %edi, %edi
	movl $66, %eax        /* SYS_THREAD_EXIT */
	syscall
1:	jmp 1b
