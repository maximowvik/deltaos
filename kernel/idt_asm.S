/* kernel/idt_asm.S — стабы векторов IDT (0..255) и общий обработчик.
 * Каждый стаб приводит стек к единому виду [vector][errcode][eip][cs][eflags]:
 * векторы без кода ошибки CPU подкладывают dummy 0. Общий стаб делает
 * pushal и вызывает idt_exception_handler(vector, err, regs). Вектор 0x80
 * сюда не попадает: ему idt.c ставит syscall_entry напрямую. */

	.text

	.globl	idt_common_stub
idt_common_stub:
	pushal
	movl	%esp, %eax		/* regs* = кадр pushal */
	pushl	%eax			/* arg3: regs */
	movl	40(%esp), %eax		/* errcode: 4 (push выше) + 32 (pushal) + 4 */
	pushl	%eax			/* arg2: errcode */
	movl	40(%esp), %eax		/* vector */
	pushl	%eax			/* arg1: vector */
	call	idt_exception_handler
	addl	$12, %esp
	/* Планировщик мог запросить переключение задач (IRQ0 или int 0x81):
	 * sched_switch_esp указывает на сохранённый pushal-кадр следующей
	 * задачи. Переключаем ESP до popal/iret. */
	movl	sched_switch_esp, %eax
	testl	%eax, %eax
	jz	.Lno_sched_switch
	movl	$0, sched_switch_esp
	movl	sched_switch_cr3, %ecx
	testl	%ecx, %ecx
	jz	.Lno_cr3_switch
	movl	%ecx, %cr3
.Lno_cr3_switch:
	movl	%eax, %esp
	movl	sched_switch_space, %eax
	movl	%eax, vmem_current_ptr
.Lno_sched_switch:
	popal
	addl	$8, %esp		/* снять vector+errcode */
	iret

	.globl	idt_vec_0
idt_vec_0:
	pushl	$0			/* dummy errcode */
	pushl	$0
	jmp	idt_common_stub

	.globl	idt_vec_1
idt_vec_1:
	pushl	$0			/* dummy errcode */
	pushl	$1
	jmp	idt_common_stub

	.globl	idt_vec_2
idt_vec_2:
	pushl	$0			/* dummy errcode */
	pushl	$2
	jmp	idt_common_stub

	.globl	idt_vec_3
idt_vec_3:
	pushl	$0			/* dummy errcode */
	pushl	$3
	jmp	idt_common_stub

	.globl	idt_vec_4
idt_vec_4:
	pushl	$0			/* dummy errcode */
	pushl	$4
	jmp	idt_common_stub

	.globl	idt_vec_5
idt_vec_5:
	pushl	$0			/* dummy errcode */
	pushl	$5
	jmp	idt_common_stub

	.globl	idt_vec_6
idt_vec_6:
	pushl	$0			/* dummy errcode */
	pushl	$6
	jmp	idt_common_stub

	.globl	idt_vec_7
idt_vec_7:
	pushl	$0			/* dummy errcode */
	pushl	$7
	jmp	idt_common_stub

	.globl	idt_vec_8
idt_vec_8:
	pushl	$8
	jmp	idt_common_stub

	.globl	idt_vec_9
idt_vec_9:
	pushl	$0			/* dummy errcode */
	pushl	$9
	jmp	idt_common_stub

	.globl	idt_vec_10
idt_vec_10:
	pushl	$10
	jmp	idt_common_stub

	.globl	idt_vec_11
idt_vec_11:
	pushl	$11
	jmp	idt_common_stub

	.globl	idt_vec_12
idt_vec_12:
	pushl	$12
	jmp	idt_common_stub

	.globl	idt_vec_13
idt_vec_13:
	pushl	$13
	jmp	idt_common_stub

	.globl	idt_vec_14
idt_vec_14:
	pushl	$14
	jmp	idt_common_stub

	.globl	idt_vec_15
idt_vec_15:
	pushl	$0			/* dummy errcode */
	pushl	$15
	jmp	idt_common_stub

	.globl	idt_vec_16
idt_vec_16:
	pushl	$0			/* dummy errcode */
	pushl	$16
	jmp	idt_common_stub

	.globl	idt_vec_17
idt_vec_17:
	pushl	$17
	jmp	idt_common_stub

	.globl	idt_vec_18
idt_vec_18:
	pushl	$0			/* dummy errcode */
	pushl	$18
	jmp	idt_common_stub

	.globl	idt_vec_19
idt_vec_19:
	pushl	$0			/* dummy errcode */
	pushl	$19
	jmp	idt_common_stub

	.globl	idt_vec_20
idt_vec_20:
	pushl	$0			/* dummy errcode */
	pushl	$20
	jmp	idt_common_stub

	.globl	idt_vec_21
idt_vec_21:
	pushl	$21
	jmp	idt_common_stub

	.globl	idt_vec_22
idt_vec_22:
	pushl	$0			/* dummy errcode */
	pushl	$22
	jmp	idt_common_stub

	.globl	idt_vec_23
idt_vec_23:
	pushl	$0			/* dummy errcode */
	pushl	$23
	jmp	idt_common_stub

	.globl	idt_vec_24
idt_vec_24:
	pushl	$0			/* dummy errcode */
	pushl	$24
	jmp	idt_common_stub

	.globl	idt_vec_25
idt_vec_25:
	pushl	$0			/* dummy errcode */
	pushl	$25
	jmp	idt_common_stub

	.globl	idt_vec_26
idt_vec_26:
	pushl	$0			/* dummy errcode */
	pushl	$26
	jmp	idt_common_stub

	.globl	idt_vec_27
idt_vec_27:
	pushl	$0			/* dummy errcode */
	pushl	$27
	jmp	idt_common_stub

	.globl	idt_vec_28
idt_vec_28:
	pushl	$0			/* dummy errcode */
	pushl	$28
	jmp	idt_common_stub

	.globl	idt_vec_29
idt_vec_29:
	pushl	$29
	jmp	idt_common_stub

	.globl	idt_vec_30
idt_vec_30:
	pushl	$30
	jmp	idt_common_stub

	.globl	idt_vec_31
idt_vec_31:
	pushl	$0			/* dummy errcode */
	pushl	$31
	jmp	idt_common_stub

	.globl	idt_vec_32
idt_vec_32:
	pushl	$0			/* dummy errcode */
	pushl	$32
	jmp	idt_common_stub

	.globl	idt_vec_33
idt_vec_33:
	pushl	$0			/* dummy errcode */
	pushl	$33
	jmp	idt_common_stub

	.globl	idt_vec_34
idt_vec_34:
	pushl	$0			/* dummy errcode */
	pushl	$34
	jmp	idt_common_stub

	.globl	idt_vec_35
idt_vec_35:
	pushl	$0			/* dummy errcode */
	pushl	$35
	jmp	idt_common_stub

	.globl	idt_vec_36
idt_vec_36:
	pushl	$0			/* dummy errcode */
	pushl	$36
	jmp	idt_common_stub

	.globl	idt_vec_37
idt_vec_37:
	pushl	$0			/* dummy errcode */
	pushl	$37
	jmp	idt_common_stub

	.globl	idt_vec_38
idt_vec_38:
	pushl	$0			/* dummy errcode */
	pushl	$38
	jmp	idt_common_stub

	.globl	idt_vec_39
idt_vec_39:
	pushl	$0			/* dummy errcode */
	pushl	$39
	jmp	idt_common_stub

	.globl	idt_vec_40
idt_vec_40:
	pushl	$0			/* dummy errcode */
	pushl	$40
	jmp	idt_common_stub

	.globl	idt_vec_41
idt_vec_41:
	pushl	$0			/* dummy errcode */
	pushl	$41
	jmp	idt_common_stub

	.globl	idt_vec_42
idt_vec_42:
	pushl	$0			/* dummy errcode */
	pushl	$42
	jmp	idt_common_stub

	.globl	idt_vec_43
idt_vec_43:
	pushl	$0			/* dummy errcode */
	pushl	$43
	jmp	idt_common_stub

	.globl	idt_vec_44
idt_vec_44:
	pushl	$0			/* dummy errcode */
	pushl	$44
	jmp	idt_common_stub

	.globl	idt_vec_45
idt_vec_45:
	pushl	$0			/* dummy errcode */
	pushl	$45
	jmp	idt_common_stub

	.globl	idt_vec_46
idt_vec_46:
	pushl	$0			/* dummy errcode */
	pushl	$46
	jmp	idt_common_stub

	.globl	idt_vec_47
idt_vec_47:
	pushl	$0			/* dummy errcode */
	pushl	$47
	jmp	idt_common_stub

	.globl	idt_vec_48
idt_vec_48:
	pushl	$0			/* dummy errcode */
	pushl	$48
	jmp	idt_common_stub

	.globl	idt_vec_49
idt_vec_49:
	pushl	$0			/* dummy errcode */
	pushl	$49
	jmp	idt_common_stub

	.globl	idt_vec_50
idt_vec_50:
	pushl	$0			/* dummy errcode */
	pushl	$50
	jmp	idt_common_stub

	.globl	idt_vec_51
idt_vec_51:
	pushl	$0			/* dummy errcode */
	pushl	$51
	jmp	idt_common_stub

	.globl	idt_vec_52
idt_vec_52:
	pushl	$0			/* dummy errcode */
	pushl	$52
	jmp	idt_common_stub

	.globl	idt_vec_53
idt_vec_53:
	pushl	$0			/* dummy errcode */
	pushl	$53
	jmp	idt_common_stub

	.globl	idt_vec_54
idt_vec_54:
	pushl	$0			/* dummy errcode */
	pushl	$54
	jmp	idt_common_stub

	.globl	idt_vec_55
idt_vec_55:
	pushl	$0			/* dummy errcode */
	pushl	$55
	jmp	idt_common_stub

	.globl	idt_vec_56
idt_vec_56:
	pushl	$0			/* dummy errcode */
	pushl	$56
	jmp	idt_common_stub

	.globl	idt_vec_57
idt_vec_57:
	pushl	$0			/* dummy errcode */
	pushl	$57
	jmp	idt_common_stub

	.globl	idt_vec_58
idt_vec_58:
	pushl	$0			/* dummy errcode */
	pushl	$58
	jmp	idt_common_stub

	.globl	idt_vec_59
idt_vec_59:
	pushl	$0			/* dummy errcode */
	pushl	$59
	jmp	idt_common_stub

	.globl	idt_vec_60
idt_vec_60:
	pushl	$0			/* dummy errcode */
	pushl	$60
	jmp	idt_common_stub

	.globl	idt_vec_61
idt_vec_61:
	pushl	$0			/* dummy errcode */
	pushl	$61
	jmp	idt_common_stub

	.globl	idt_vec_62
idt_vec_62:
	pushl	$0			/* dummy errcode */
	pushl	$62
	jmp	idt_common_stub

	.globl	idt_vec_63
idt_vec_63:
	pushl	$0			/* dummy errcode */
	pushl	$63
	jmp	idt_common_stub

	.globl	idt_vec_64
idt_vec_64:
	pushl	$0			/* dummy errcode */
	pushl	$64
	jmp	idt_common_stub

	.globl	idt_vec_65
idt_vec_65:
	pushl	$0			/* dummy errcode */
	pushl	$65
	jmp	idt_common_stub

	.globl	idt_vec_66
idt_vec_66:
	pushl	$0			/* dummy errcode */
	pushl	$66
	jmp	idt_common_stub

	.globl	idt_vec_67
idt_vec_67:
	pushl	$0			/* dummy errcode */
	pushl	$67
	jmp	idt_common_stub

	.globl	idt_vec_68
idt_vec_68:
	pushl	$0			/* dummy errcode */
	pushl	$68
	jmp	idt_common_stub

	.globl	idt_vec_69
idt_vec_69:
	pushl	$0			/* dummy errcode */
	pushl	$69
	jmp	idt_common_stub

	.globl	idt_vec_70
idt_vec_70:
	pushl	$0			/* dummy errcode */
	pushl	$70
	jmp	idt_common_stub

	.globl	idt_vec_71
idt_vec_71:
	pushl	$0			/* dummy errcode */
	pushl	$71
	jmp	idt_common_stub

	.globl	idt_vec_72
idt_vec_72:
	pushl	$0			/* dummy errcode */
	pushl	$72
	jmp	idt_common_stub

	.globl	idt_vec_73
idt_vec_73:
	pushl	$0			/* dummy errcode */
	pushl	$73
	jmp	idt_common_stub

	.globl	idt_vec_74
idt_vec_74:
	pushl	$0			/* dummy errcode */
	pushl	$74
	jmp	idt_common_stub

	.globl	idt_vec_75
idt_vec_75:
	pushl	$0			/* dummy errcode */
	pushl	$75
	jmp	idt_common_stub

	.globl	idt_vec_76
idt_vec_76:
	pushl	$0			/* dummy errcode */
	pushl	$76
	jmp	idt_common_stub

	.globl	idt_vec_77
idt_vec_77:
	pushl	$0			/* dummy errcode */
	pushl	$77
	jmp	idt_common_stub

	.globl	idt_vec_78
idt_vec_78:
	pushl	$0			/* dummy errcode */
	pushl	$78
	jmp	idt_common_stub

	.globl	idt_vec_79
idt_vec_79:
	pushl	$0			/* dummy errcode */
	pushl	$79
	jmp	idt_common_stub

	.globl	idt_vec_80
idt_vec_80:
	pushl	$0			/* dummy errcode */
	pushl	$80
	jmp	idt_common_stub

	.globl	idt_vec_81
idt_vec_81:
	pushl	$0			/* dummy errcode */
	pushl	$81
	jmp	idt_common_stub

	.globl	idt_vec_82
idt_vec_82:
	pushl	$0			/* dummy errcode */
	pushl	$82
	jmp	idt_common_stub

	.globl	idt_vec_83
idt_vec_83:
	pushl	$0			/* dummy errcode */
	pushl	$83
	jmp	idt_common_stub

	.globl	idt_vec_84
idt_vec_84:
	pushl	$0			/* dummy errcode */
	pushl	$84
	jmp	idt_common_stub

	.globl	idt_vec_85
idt_vec_85:
	pushl	$0			/* dummy errcode */
	pushl	$85
	jmp	idt_common_stub

	.globl	idt_vec_86
idt_vec_86:
	pushl	$0			/* dummy errcode */
	pushl	$86
	jmp	idt_common_stub

	.globl	idt_vec_87
idt_vec_87:
	pushl	$0			/* dummy errcode */
	pushl	$87
	jmp	idt_common_stub

	.globl	idt_vec_88
idt_vec_88:
	pushl	$0			/* dummy errcode */
	pushl	$88
	jmp	idt_common_stub

	.globl	idt_vec_89
idt_vec_89:
	pushl	$0			/* dummy errcode */
	pushl	$89
	jmp	idt_common_stub

	.globl	idt_vec_90
idt_vec_90:
	pushl	$0			/* dummy errcode */
	pushl	$90
	jmp	idt_common_stub

	.globl	idt_vec_91
idt_vec_91:
	pushl	$0			/* dummy errcode */
	pushl	$91
	jmp	idt_common_stub

	.globl	idt_vec_92
idt_vec_92:
	pushl	$0			/* dummy errcode */
	pushl	$92
	jmp	idt_common_stub

	.globl	idt_vec_93
idt_vec_93:
	pushl	$0			/* dummy errcode */
	pushl	$93
	jmp	idt_common_stub

	.globl	idt_vec_94
idt_vec_94:
	pushl	$0			/* dummy errcode */
	pushl	$94
	jmp	idt_common_stub

	.globl	idt_vec_95
idt_vec_95:
	pushl	$0			/* dummy errcode */
	pushl	$95
	jmp	idt_common_stub

	.globl	idt_vec_96
idt_vec_96:
	pushl	$0			/* dummy errcode */
	pushl	$96
	jmp	idt_common_stub

	.globl	idt_vec_97
idt_vec_97:
	pushl	$0			/* dummy errcode */
	pushl	$97
	jmp	idt_common_stub

	.globl	idt_vec_98
idt_vec_98:
	pushl	$0			/* dummy errcode */
	pushl	$98
	jmp	idt_common_stub

	.globl	idt_vec_99
idt_vec_99:
	pushl	$0			/* dummy errcode */
	pushl	$99
	jmp	idt_common_stub

	.globl	idt_vec_100
idt_vec_100:
	pushl	$0			/* dummy errcode */
	pushl	$100
	jmp	idt_common_stub

	.globl	idt_vec_101
idt_vec_101:
	pushl	$0			/* dummy errcode */
	pushl	$101
	jmp	idt_common_stub

	.globl	idt_vec_102
idt_vec_102:
	pushl	$0			/* dummy errcode */
	pushl	$102
	jmp	idt_common_stub

	.globl	idt_vec_103
idt_vec_103:
	pushl	$0			/* dummy errcode */
	pushl	$103
	jmp	idt_common_stub

	.globl	idt_vec_104
idt_vec_104:
	pushl	$0			/* dummy errcode */
	pushl	$104
	jmp	idt_common_stub

	.globl	idt_vec_105
idt_vec_105:
	pushl	$0			/* dummy errcode */
	pushl	$105
	jmp	idt_common_stub

	.globl	idt_vec_106
idt_vec_106:
	pushl	$0			/* dummy errcode */
	pushl	$106
	jmp	idt_common_stub

	.globl	idt_vec_107
idt_vec_107:
	pushl	$0			/* dummy errcode */
	pushl	$107
	jmp	idt_common_stub

	.globl	idt_vec_108
idt_vec_108:
	pushl	$0			/* dummy errcode */
	pushl	$108
	jmp	idt_common_stub

	.globl	idt_vec_109
idt_vec_109:
	pushl	$0			/* dummy errcode */
	pushl	$109
	jmp	idt_common_stub

	.globl	idt_vec_110
idt_vec_110:
	pushl	$0			/* dummy errcode */
	pushl	$110
	jmp	idt_common_stub

	.globl	idt_vec_111
idt_vec_111:
	pushl	$0			/* dummy errcode */
	pushl	$111
	jmp	idt_common_stub

	.globl	idt_vec_112
idt_vec_112:
	pushl	$0			/* dummy errcode */
	pushl	$112
	jmp	idt_common_stub

	.globl	idt_vec_113
idt_vec_113:
	pushl	$0			/* dummy errcode */
	pushl	$113
	jmp	idt_common_stub

	.globl	idt_vec_114
idt_vec_114:
	pushl	$0			/* dummy errcode */
	pushl	$114
	jmp	idt_common_stub

	.globl	idt_vec_115
idt_vec_115:
	pushl	$0			/* dummy errcode */
	pushl	$115
	jmp	idt_common_stub

	.globl	idt_vec_116
idt_vec_116:
	pushl	$0			/* dummy errcode */
	pushl	$116
	jmp	idt_common_stub

	.globl	idt_vec_117
idt_vec_117:
	pushl	$0			/* dummy errcode */
	pushl	$117
	jmp	idt_common_stub

	.globl	idt_vec_118
idt_vec_118:
	pushl	$0			/* dummy errcode */
	pushl	$118
	jmp	idt_common_stub

	.globl	idt_vec_119
idt_vec_119:
	pushl	$0			/* dummy errcode */
	pushl	$119
	jmp	idt_common_stub

	.globl	idt_vec_120
idt_vec_120:
	pushl	$0			/* dummy errcode */
	pushl	$120
	jmp	idt_common_stub

	.globl	idt_vec_121
idt_vec_121:
	pushl	$0			/* dummy errcode */
	pushl	$121
	jmp	idt_common_stub

	.globl	idt_vec_122
idt_vec_122:
	pushl	$0			/* dummy errcode */
	pushl	$122
	jmp	idt_common_stub

	.globl	idt_vec_123
idt_vec_123:
	pushl	$0			/* dummy errcode */
	pushl	$123
	jmp	idt_common_stub

	.globl	idt_vec_124
idt_vec_124:
	pushl	$0			/* dummy errcode */
	pushl	$124
	jmp	idt_common_stub

	.globl	idt_vec_125
idt_vec_125:
	pushl	$0			/* dummy errcode */
	pushl	$125
	jmp	idt_common_stub

	.globl	idt_vec_126
idt_vec_126:
	pushl	$0			/* dummy errcode */
	pushl	$126
	jmp	idt_common_stub

	.globl	idt_vec_127
idt_vec_127:
	pushl	$0			/* dummy errcode */
	pushl	$127
	jmp	idt_common_stub

	.globl	idt_vec_128
idt_vec_128:
	pushl	$0			/* dummy errcode */
	pushl	$128
	jmp	idt_common_stub

	.globl	idt_vec_129
idt_vec_129:
	pushl	$0			/* dummy errcode */
	pushl	$129
	jmp	idt_common_stub

	.globl	idt_vec_130
idt_vec_130:
	pushl	$0			/* dummy errcode */
	pushl	$130
	jmp	idt_common_stub

	.globl	idt_vec_131
idt_vec_131:
	pushl	$0			/* dummy errcode */
	pushl	$131
	jmp	idt_common_stub

	.globl	idt_vec_132
idt_vec_132:
	pushl	$0			/* dummy errcode */
	pushl	$132
	jmp	idt_common_stub

	.globl	idt_vec_133
idt_vec_133:
	pushl	$0			/* dummy errcode */
	pushl	$133
	jmp	idt_common_stub

	.globl	idt_vec_134
idt_vec_134:
	pushl	$0			/* dummy errcode */
	pushl	$134
	jmp	idt_common_stub

	.globl	idt_vec_135
idt_vec_135:
	pushl	$0			/* dummy errcode */
	pushl	$135
	jmp	idt_common_stub

	.globl	idt_vec_136
idt_vec_136:
	pushl	$0			/* dummy errcode */
	pushl	$136
	jmp	idt_common_stub

	.globl	idt_vec_137
idt_vec_137:
	pushl	$0			/* dummy errcode */
	pushl	$137
	jmp	idt_common_stub

	.globl	idt_vec_138
idt_vec_138:
	pushl	$0			/* dummy errcode */
	pushl	$138
	jmp	idt_common_stub

	.globl	idt_vec_139
idt_vec_139:
	pushl	$0			/* dummy errcode */
	pushl	$139
	jmp	idt_common_stub

	.globl	idt_vec_140
idt_vec_140:
	pushl	$0			/* dummy errcode */
	pushl	$140
	jmp	idt_common_stub

	.globl	idt_vec_141
idt_vec_141:
	pushl	$0			/* dummy errcode */
	pushl	$141
	jmp	idt_common_stub

	.globl	idt_vec_142
idt_vec_142:
	pushl	$0			/* dummy errcode */
	pushl	$142
	jmp	idt_common_stub

	.globl	idt_vec_143
idt_vec_143:
	pushl	$0			/* dummy errcode */
	pushl	$143
	jmp	idt_common_stub

	.globl	idt_vec_144
idt_vec_144:
	pushl	$0			/* dummy errcode */
	pushl	$144
	jmp	idt_common_stub

	.globl	idt_vec_145
idt_vec_145:
	pushl	$0			/* dummy errcode */
	pushl	$145
	jmp	idt_common_stub

	.globl	idt_vec_146
idt_vec_146:
	pushl	$0			/* dummy errcode */
	pushl	$146
	jmp	idt_common_stub

	.globl	idt_vec_147
idt_vec_147:
	pushl	$0			/* dummy errcode */
	pushl	$147
	jmp	idt_common_stub

	.globl	idt_vec_148
idt_vec_148:
	pushl	$0			/* dummy errcode */
	pushl	$148
	jmp	idt_common_stub

	.globl	idt_vec_149
idt_vec_149:
	pushl	$0			/* dummy errcode */
	pushl	$149
	jmp	idt_common_stub

	.globl	idt_vec_150
idt_vec_150:
	pushl	$0			/* dummy errcode */
	pushl	$150
	jmp	idt_common_stub

	.globl	idt_vec_151
idt_vec_151:
	pushl	$0			/* dummy errcode */
	pushl	$151
	jmp	idt_common_stub

	.globl	idt_vec_152
idt_vec_152:
	pushl	$0			/* dummy errcode */
	pushl	$152
	jmp	idt_common_stub

	.globl	idt_vec_153
idt_vec_153:
	pushl	$0			/* dummy errcode */
	pushl	$153
	jmp	idt_common_stub

	.globl	idt_vec_154
idt_vec_154:
	pushl	$0			/* dummy errcode */
	pushl	$154
	jmp	idt_common_stub

	.globl	idt_vec_155
idt_vec_155:
	pushl	$0			/* dummy errcode */
	pushl	$155
	jmp	idt_common_stub

	.globl	idt_vec_156
idt_vec_156:
	pushl	$0			/* dummy errcode */
	pushl	$156
	jmp	idt_common_stub

	.globl	idt_vec_157
idt_vec_157:
	pushl	$0			/* dummy errcode */
	pushl	$157
	jmp	idt_common_stub

	.globl	idt_vec_158
idt_vec_158:
	pushl	$0			/* dummy errcode */
	pushl	$158
	jmp	idt_common_stub

	.globl	idt_vec_159
idt_vec_159:
	pushl	$0			/* dummy errcode */
	pushl	$159
	jmp	idt_common_stub

	.globl	idt_vec_160
idt_vec_160:
	pushl	$0			/* dummy errcode */
	pushl	$160
	jmp	idt_common_stub

	.globl	idt_vec_161
idt_vec_161:
	pushl	$0			/* dummy errcode */
	pushl	$161
	jmp	idt_common_stub

	.globl	idt_vec_162
idt_vec_162:
	pushl	$0			/* dummy errcode */
	pushl	$162
	jmp	idt_common_stub

	.globl	idt_vec_163
idt_vec_163:
	pushl	$0			/* dummy errcode */
	pushl	$163
	jmp	idt_common_stub

	.globl	idt_vec_164
idt_vec_164:
	pushl	$0			/* dummy errcode */
	pushl	$164
	jmp	idt_common_stub

	.globl	idt_vec_165
idt_vec_165:
	pushl	$0			/* dummy errcode */
	pushl	$165
	jmp	idt_common_stub

	.globl	idt_vec_166
idt_vec_166:
	pushl	$0			/* dummy errcode */
	pushl	$166
	jmp	idt_common_stub

	.globl	idt_vec_167
idt_vec_167:
	pushl	$0			/* dummy errcode */
	pushl	$167
	jmp	idt_common_stub

	.globl	idt_vec_168
idt_vec_168:
	pushl	$0			/* dummy errcode */
	pushl	$168
	jmp	idt_common_stub

	.globl	idt_vec_169
idt_vec_169:
	pushl	$0			/* dummy errcode */
	pushl	$169
	jmp	idt_common_stub

	.globl	idt_vec_170
idt_vec_170:
	pushl	$0			/* dummy errcode */
	pushl	$170
	jmp	idt_common_stub

	.globl	idt_vec_171
idt_vec_171:
	pushl	$0			/* dummy errcode */
	pushl	$171
	jmp	idt_common_stub

	.globl	idt_vec_172
idt_vec_172:
	pushl	$0			/* dummy errcode */
	pushl	$172
	jmp	idt_common_stub

	.globl	idt_vec_173
idt_vec_173:
	pushl	$0			/* dummy errcode */
	pushl	$173
	jmp	idt_common_stub

	.globl	idt_vec_174
idt_vec_174:
	pushl	$0			/* dummy errcode */
	pushl	$174
	jmp	idt_common_stub

	.globl	idt_vec_175
idt_vec_175:
	pushl	$0			/* dummy errcode */
	pushl	$175
	jmp	idt_common_stub

	.globl	idt_vec_176
idt_vec_176:
	pushl	$0			/* dummy errcode */
	pushl	$176
	jmp	idt_common_stub

	.globl	idt_vec_177
idt_vec_177:
	pushl	$0			/* dummy errcode */
	pushl	$177
	jmp	idt_common_stub

	.globl	idt_vec_178
idt_vec_178:
	pushl	$0			/* dummy errcode */
	pushl	$178
	jmp	idt_common_stub

	.globl	idt_vec_179
idt_vec_179:
	pushl	$0			/* dummy errcode */
	pushl	$179
	jmp	idt_common_stub

	.globl	idt_vec_180
idt_vec_180:
	pushl	$0			/* dummy errcode */
	pushl	$180
	jmp	idt_common_stub

	.globl	idt_vec_181
idt_vec_181:
	pushl	$0			/* dummy errcode */
	pushl	$181
	jmp	idt_common_stub

	.globl	idt_vec_182
idt_vec_182:
	pushl	$0			/* dummy errcode */
	pushl	$182
	jmp	idt_common_stub

	.globl	idt_vec_183
idt_vec_183:
	pushl	$0			/* dummy errcode */
	pushl	$183
	jmp	idt_common_stub

	.globl	idt_vec_184
idt_vec_184:
	pushl	$0			/* dummy errcode */
	pushl	$184
	jmp	idt_common_stub

	.globl	idt_vec_185
idt_vec_185:
	pushl	$0			/* dummy errcode */
	pushl	$185
	jmp	idt_common_stub

	.globl	idt_vec_186
idt_vec_186:
	pushl	$0			/* dummy errcode */
	pushl	$186
	jmp	idt_common_stub

	.globl	idt_vec_187
idt_vec_187:
	pushl	$0			/* dummy errcode */
	pushl	$187
	jmp	idt_common_stub

	.globl	idt_vec_188
idt_vec_188:
	pushl	$0			/* dummy errcode */
	pushl	$188
	jmp	idt_common_stub

	.globl	idt_vec_189
idt_vec_189:
	pushl	$0			/* dummy errcode */
	pushl	$189
	jmp	idt_common_stub

	.globl	idt_vec_190
idt_vec_190:
	pushl	$0			/* dummy errcode */
	pushl	$190
	jmp	idt_common_stub

	.globl	idt_vec_191
idt_vec_191:
	pushl	$0			/* dummy errcode */
	pushl	$191
	jmp	idt_common_stub

	.globl	idt_vec_192
idt_vec_192:
	pushl	$0			/* dummy errcode */
	pushl	$192
	jmp	idt_common_stub

	.globl	idt_vec_193
idt_vec_193:
	pushl	$0			/* dummy errcode */
	pushl	$193
	jmp	idt_common_stub

	.globl	idt_vec_194
idt_vec_194:
	pushl	$0			/* dummy errcode */
	pushl	$194
	jmp	idt_common_stub

	.globl	idt_vec_195
idt_vec_195:
	pushl	$0			/* dummy errcode */
	pushl	$195
	jmp	idt_common_stub

	.globl	idt_vec_196
idt_vec_196:
	pushl	$0			/* dummy errcode */
	pushl	$196
	jmp	idt_common_stub

	.globl	idt_vec_197
idt_vec_197:
	pushl	$0			/* dummy errcode */
	pushl	$197
	jmp	idt_common_stub

	.globl	idt_vec_198
idt_vec_198:
	pushl	$0			/* dummy errcode */
	pushl	$198
	jmp	idt_common_stub

	.globl	idt_vec_199
idt_vec_199:
	pushl	$0			/* dummy errcode */
	pushl	$199
	jmp	idt_common_stub

	.globl	idt_vec_200
idt_vec_200:
	pushl	$0			/* dummy errcode */
	pushl	$200
	jmp	idt_common_stub

	.globl	idt_vec_201
idt_vec_201:
	pushl	$0			/* dummy errcode */
	pushl	$201
	jmp	idt_common_stub

	.globl	idt_vec_202
idt_vec_202:
	pushl	$0			/* dummy errcode */
	pushl	$202
	jmp	idt_common_stub

	.globl	idt_vec_203
idt_vec_203:
	pushl	$0			/* dummy errcode */
	pushl	$203
	jmp	idt_common_stub

	.globl	idt_vec_204
idt_vec_204:
	pushl	$0			/* dummy errcode */
	pushl	$204
	jmp	idt_common_stub

	.globl	idt_vec_205
idt_vec_205:
	pushl	$0			/* dummy errcode */
	pushl	$205
	jmp	idt_common_stub

	.globl	idt_vec_206
idt_vec_206:
	pushl	$0			/* dummy errcode */
	pushl	$206
	jmp	idt_common_stub

	.globl	idt_vec_207
idt_vec_207:
	pushl	$0			/* dummy errcode */
	pushl	$207
	jmp	idt_common_stub

	.globl	idt_vec_208
idt_vec_208:
	pushl	$0			/* dummy errcode */
	pushl	$208
	jmp	idt_common_stub

	.globl	idt_vec_209
idt_vec_209:
	pushl	$0			/* dummy errcode */
	pushl	$209
	jmp	idt_common_stub

	.globl	idt_vec_210
idt_vec_210:
	pushl	$0			/* dummy errcode */
	pushl	$210
	jmp	idt_common_stub

	.globl	idt_vec_211
idt_vec_211:
	pushl	$0			/* dummy errcode */
	pushl	$211
	jmp	idt_common_stub

	.globl	idt_vec_212
idt_vec_212:
	pushl	$0			/* dummy errcode */
	pushl	$212
	jmp	idt_common_stub

	.globl	idt_vec_213
idt_vec_213:
	pushl	$0			/* dummy errcode */
	pushl	$213
	jmp	idt_common_stub

	.globl	idt_vec_214
idt_vec_214:
	pushl	$0			/* dummy errcode */
	pushl	$214
	jmp	idt_common_stub

	.globl	idt_vec_215
idt_vec_215:
	pushl	$0			/* dummy errcode */
	pushl	$215
	jmp	idt_common_stub

	.globl	idt_vec_216
idt_vec_216:
	pushl	$0			/* dummy errcode */
	pushl	$216
	jmp	idt_common_stub

	.globl	idt_vec_217
idt_vec_217:
	pushl	$0			/* dummy errcode */
	pushl	$217
	jmp	idt_common_stub

	.globl	idt_vec_218
idt_vec_218:
	pushl	$0			/* dummy errcode */
	pushl	$218
	jmp	idt_common_stub

	.globl	idt_vec_219
idt_vec_219:
	pushl	$0			/* dummy errcode */
	pushl	$219
	jmp	idt_common_stub

	.globl	idt_vec_220
idt_vec_220:
	pushl	$0			/* dummy errcode */
	pushl	$220
	jmp	idt_common_stub

	.globl	idt_vec_221
idt_vec_221:
	pushl	$0			/* dummy errcode */
	pushl	$221
	jmp	idt_common_stub

	.globl	idt_vec_222
idt_vec_222:
	pushl	$0			/* dummy errcode */
	pushl	$222
	jmp	idt_common_stub

	.globl	idt_vec_223
idt_vec_223:
	pushl	$0			/* dummy errcode */
	pushl	$223
	jmp	idt_common_stub

	.globl	idt_vec_224
idt_vec_224:
	pushl	$0			/* dummy errcode */
	pushl	$224
	jmp	idt_common_stub

	.globl	idt_vec_225
idt_vec_225:
	pushl	$0			/* dummy errcode */
	pushl	$225
	jmp	idt_common_stub

	.globl	idt_vec_226
idt_vec_226:
	pushl	$0			/* dummy errcode */
	pushl	$226
	jmp	idt_common_stub

	.globl	idt_vec_227
idt_vec_227:
	pushl	$0			/* dummy errcode */
	pushl	$227
	jmp	idt_common_stub

	.globl	idt_vec_228
idt_vec_228:
	pushl	$0			/* dummy errcode */
	pushl	$228
	jmp	idt_common_stub

	.globl	idt_vec_229
idt_vec_229:
	pushl	$0			/* dummy errcode */
	pushl	$229
	jmp	idt_common_stub

	.globl	idt_vec_230
idt_vec_230:
	pushl	$0			/* dummy errcode */
	pushl	$230
	jmp	idt_common_stub

	.globl	idt_vec_231
idt_vec_231:
	pushl	$0			/* dummy errcode */
	pushl	$231
	jmp	idt_common_stub

	.globl	idt_vec_232
idt_vec_232:
	pushl	$0			/* dummy errcode */
	pushl	$232
	jmp	idt_common_stub

	.globl	idt_vec_233
idt_vec_233:
	pushl	$0			/* dummy errcode */
	pushl	$233
	jmp	idt_common_stub

	.globl	idt_vec_234
idt_vec_234:
	pushl	$0			/* dummy errcode */
	pushl	$234
	jmp	idt_common_stub

	.globl	idt_vec_235
idt_vec_235:
	pushl	$0			/* dummy errcode */
	pushl	$235
	jmp	idt_common_stub

	.globl	idt_vec_236
idt_vec_236:
	pushl	$0			/* dummy errcode */
	pushl	$236
	jmp	idt_common_stub

	.globl	idt_vec_237
idt_vec_237:
	pushl	$0			/* dummy errcode */
	pushl	$237
	jmp	idt_common_stub

	.globl	idt_vec_238
idt_vec_238:
	pushl	$0			/* dummy errcode */
	pushl	$238
	jmp	idt_common_stub

	.globl	idt_vec_239
idt_vec_239:
	pushl	$0			/* dummy errcode */
	pushl	$239
	jmp	idt_common_stub

	.globl	idt_vec_240
idt_vec_240:
	pushl	$0			/* dummy errcode */
	pushl	$240
	jmp	idt_common_stub

	.globl	idt_vec_241
idt_vec_241:
	pushl	$0			/* dummy errcode */
	pushl	$241
	jmp	idt_common_stub

	.globl	idt_vec_242
idt_vec_242:
	pushl	$0			/* dummy errcode */
	pushl	$242
	jmp	idt_common_stub

	.globl	idt_vec_243
idt_vec_243:
	pushl	$0			/* dummy errcode */
	pushl	$243
	jmp	idt_common_stub

	.globl	idt_vec_244
idt_vec_244:
	pushl	$0			/* dummy errcode */
	pushl	$244
	jmp	idt_common_stub

	.globl	idt_vec_245
idt_vec_245:
	pushl	$0			/* dummy errcode */
	pushl	$245
	jmp	idt_common_stub

	.globl	idt_vec_246
idt_vec_246:
	pushl	$0			/* dummy errcode */
	pushl	$246
	jmp	idt_common_stub

	.globl	idt_vec_247
idt_vec_247:
	pushl	$0			/* dummy errcode */
	pushl	$247
	jmp	idt_common_stub

	.globl	idt_vec_248
idt_vec_248:
	pushl	$0			/* dummy errcode */
	pushl	$248
	jmp	idt_common_stub

	.globl	idt_vec_249
idt_vec_249:
	pushl	$0			/* dummy errcode */
	pushl	$249
	jmp	idt_common_stub

	.globl	idt_vec_250
idt_vec_250:
	pushl	$0			/* dummy errcode */
	pushl	$250
	jmp	idt_common_stub

	.globl	idt_vec_251
idt_vec_251:
	pushl	$0			/* dummy errcode */
	pushl	$251
	jmp	idt_common_stub

	.globl	idt_vec_252
idt_vec_252:
	pushl	$0			/* dummy errcode */
	pushl	$252
	jmp	idt_common_stub

	.globl	idt_vec_253
idt_vec_253:
	pushl	$0			/* dummy errcode */
	pushl	$253
	jmp	idt_common_stub

	.globl	idt_vec_254
idt_vec_254:
	pushl	$0			/* dummy errcode */
	pushl	$254
	jmp	idt_common_stub

	.globl	idt_vec_255
idt_vec_255:
	pushl	$0			/* dummy errcode */
	pushl	$255
	jmp	idt_common_stub
