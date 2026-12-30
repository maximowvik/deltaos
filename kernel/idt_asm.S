/* kernel/idt_asm.S — 64-битные стабы векторов IDT (0..255). */
	.text

	.globl idt_common_stub
idt_common_stub:
	/* Прерывание из ring3 приходит без swapgs: переключаемся на
	 * per-CPU GS.base только если CS кадра имеет RPL=3. */
	testb $3, 24(%rsp)
	jz .Lidt_no_gs_in
	swapgs
.Lidt_no_gs_in:
	pushq %r15
	pushq %r14
	pushq %r13
	pushq %r12
	pushq %r11
	pushq %r10
	pushq %r9
	pushq %r8
	pushq %rax
	pushq %rcx
	pushq %rdx
	pushq %rbx
	/* Слот pushal-ESP (frame[3]): реальный RSP на момент исключения
	 * (до кадра CPU). После 12 pushq (96 байт) и двух слов стаба
	 * (vector/errcode) entry_rsp = R - 40, т.е. R = rsp + 96 + 40. */
	leaq 136(%rsp), %rax
	pushq %rax
	pushq %rbp
	pushq %rsi
	pushq %rdi
	movq %rsp, %rdx
	movq 136(%rsp), %rsi
	movq 128(%rsp), %rdi
	call idt_exception_handler
	/* SYS-002: switch-поля принадлежат текущему CPU (GS.base).
	 * Особые входы не трогают временные поля syscall (offset 8..40):
	 * NMI/#DF/#MC используют отдельные IST-стеки и фатально
	 * завершаются, а IRQ/исключения пишут только switch-поля и irq_frame. */
	movq %gs:56, %rax
	testq %rax, %rax
	jz .Lno_sched_switch
	movq $0, %gs:56
	movq %gs:64, %rcx
	testq %rcx, %rcx
	jz .Lno_cr3_switch
	movq %rcx, %cr3
.Lno_cr3_switch:
	movq %rax, %rsp
	/* Текущее адресное пространство уже записано в per-CPU switch_space
	 * (offset 72) в sched_request_switch(); глобальный указатель не трогаем. */
.Lno_sched_switch:
	popq %rdi
	popq %rsi
	popq %rbp
	addq $8, %rsp
	popq %rbx
	popq %rdx
	popq %rcx
	popq %rax
	popq %r8
	popq %r9
	popq %r10
	popq %r11
	popq %r12
	popq %r13
	popq %r14
	popq %r15
	addq	$16, %rsp
	/* Возврат в ring3 требует обратного swapgs. */
	cli
	testb $3, 8(%rsp)
	jz .Lidt_no_gs_out
	swapgs
.Lidt_no_gs_out:
	iretq

	.globl idt_vec_0
idt_vec_0:
	pushq $0
	pushq $0
	jmp idt_common_stub

	.globl idt_vec_1
idt_vec_1:
	pushq $0
	pushq $1
	jmp idt_common_stub

	.globl idt_vec_2
idt_vec_2:
	pushq $0
	pushq $2
	jmp idt_common_stub

	.globl idt_vec_3
idt_vec_3:
	pushq $0
	pushq $3
	jmp idt_common_stub

	.globl idt_vec_4
idt_vec_4:
	pushq $0
	pushq $4
	jmp idt_common_stub

	.globl idt_vec_5
idt_vec_5:
	pushq $0
	pushq $5
	jmp idt_common_stub

	.globl idt_vec_6
idt_vec_6:
	pushq $0
	pushq $6
	jmp idt_common_stub

	.globl idt_vec_7
idt_vec_7:
	pushq $0
	pushq $7
	jmp idt_common_stub

	.globl idt_vec_8
idt_vec_8:
	pushq $8
	jmp idt_common_stub

	.globl idt_vec_9
idt_vec_9:
	pushq $0
	pushq $9
	jmp idt_common_stub

	.globl idt_vec_10
idt_vec_10:
	pushq $10
	jmp idt_common_stub

	.globl idt_vec_11
idt_vec_11:
	pushq $11
	jmp idt_common_stub

	.globl idt_vec_12
idt_vec_12:
	pushq $12
	jmp idt_common_stub

	.globl idt_vec_13
idt_vec_13:
	pushq $13
	jmp idt_common_stub

	.globl idt_vec_14
idt_vec_14:
	pushq $14
	jmp idt_common_stub

	.globl idt_vec_15
idt_vec_15:
	pushq $0
	pushq $15
	jmp idt_common_stub

	.globl idt_vec_16
idt_vec_16:
	pushq $0
	pushq $16
	jmp idt_common_stub

	.globl idt_vec_17
idt_vec_17:
	pushq $17
	jmp idt_common_stub

	.globl idt_vec_18
idt_vec_18:
	pushq $0
	pushq $18
	jmp idt_common_stub

	.globl idt_vec_19
idt_vec_19:
	pushq $0
	pushq $19
	jmp idt_common_stub

	.globl idt_vec_20
idt_vec_20:
	pushq $0
	pushq $20
	jmp idt_common_stub

	.globl idt_vec_21
idt_vec_21:
	pushq $21
	jmp idt_common_stub

	.globl idt_vec_22
idt_vec_22:
	pushq $0
	pushq $22
	jmp idt_common_stub

	.globl idt_vec_23
idt_vec_23:
	pushq $0
	pushq $23
	jmp idt_common_stub

	.globl idt_vec_24
idt_vec_24:
	pushq $0
	pushq $24
	jmp idt_common_stub

	.globl idt_vec_25
idt_vec_25:
	pushq $0
	pushq $25
	jmp idt_common_stub

	.globl idt_vec_26
idt_vec_26:
	pushq $0
	pushq $26
	jmp idt_common_stub

	.globl idt_vec_27
idt_vec_27:
	pushq $0
	pushq $27
	jmp idt_common_stub

	.globl idt_vec_28
idt_vec_28:
	pushq $0
	pushq $28
	jmp idt_common_stub

	.globl idt_vec_29
idt_vec_29:
	pushq $29
	jmp idt_common_stub

	.globl idt_vec_30
idt_vec_30:
	pushq $30
	jmp idt_common_stub

	.globl idt_vec_31
idt_vec_31:
	pushq $0
	pushq $31
	jmp idt_common_stub

	.globl idt_vec_32
idt_vec_32:
	pushq $0
	pushq $32
	jmp idt_common_stub

	.globl idt_vec_33
idt_vec_33:
	pushq $0
	pushq $33
	jmp idt_common_stub

	.globl idt_vec_34
idt_vec_34:
	pushq $0
	pushq $34
	jmp idt_common_stub

	.globl idt_vec_35
idt_vec_35:
	pushq $0
	pushq $35
	jmp idt_common_stub

	.globl idt_vec_36
idt_vec_36:
	pushq $0
	pushq $36
	jmp idt_common_stub

	.globl idt_vec_37
idt_vec_37:
	pushq $0
	pushq $37
	jmp idt_common_stub

	.globl idt_vec_38
idt_vec_38:
	pushq $0
	pushq $38
	jmp idt_common_stub

	.globl idt_vec_39
idt_vec_39:
	pushq $0
	pushq $39
	jmp idt_common_stub

	.globl idt_vec_40
idt_vec_40:
	pushq $0
	pushq $40
	jmp idt_common_stub

	.globl idt_vec_41
idt_vec_41:
	pushq $0
	pushq $41
	jmp idt_common_stub

	.globl idt_vec_42
idt_vec_42:
	pushq $0
	pushq $42
	jmp idt_common_stub

	.globl idt_vec_43
idt_vec_43:
	pushq $0
	pushq $43
	jmp idt_common_stub

	.globl idt_vec_44
idt_vec_44:
	pushq $0
	pushq $44
	jmp idt_common_stub

	.globl idt_vec_45
idt_vec_45:
	pushq $0
	pushq $45
	jmp idt_common_stub

	.globl idt_vec_46
idt_vec_46:
	pushq $0
	pushq $46
	jmp idt_common_stub

	.globl idt_vec_47
idt_vec_47:
	pushq $0
	pushq $47
	jmp idt_common_stub

	.globl idt_vec_48
idt_vec_48:
	pushq $0
	pushq $48
	jmp idt_common_stub

	.globl idt_vec_49
idt_vec_49:
	pushq $0
	pushq $49
	jmp idt_common_stub

	.globl idt_vec_50
idt_vec_50:
	pushq $0
	pushq $50
	jmp idt_common_stub

	.globl idt_vec_51
idt_vec_51:
	pushq $0
	pushq $51
	jmp idt_common_stub

	.globl idt_vec_52
idt_vec_52:
	pushq $0
	pushq $52
	jmp idt_common_stub

	.globl idt_vec_53
idt_vec_53:
	pushq $0
	pushq $53
	jmp idt_common_stub

	.globl idt_vec_54
idt_vec_54:
	pushq $0
	pushq $54
	jmp idt_common_stub

	.globl idt_vec_55
idt_vec_55:
	pushq $0
	pushq $55
	jmp idt_common_stub

	.globl idt_vec_56
idt_vec_56:
	pushq $0
	pushq $56
	jmp idt_common_stub

	.globl idt_vec_57
idt_vec_57:
	pushq $0
	pushq $57
	jmp idt_common_stub

	.globl idt_vec_58
idt_vec_58:
	pushq $0
	pushq $58
	jmp idt_common_stub

	.globl idt_vec_59
idt_vec_59:
	pushq $0
	pushq $59
	jmp idt_common_stub

	.globl idt_vec_60
idt_vec_60:
	pushq $0
	pushq $60
	jmp idt_common_stub

	.globl idt_vec_61
idt_vec_61:
	pushq $0
	pushq $61
	jmp idt_common_stub

	.globl idt_vec_62
idt_vec_62:
	pushq $0
	pushq $62
	jmp idt_common_stub

	.globl idt_vec_63
idt_vec_63:
	pushq $0
	pushq $63
	jmp idt_common_stub

	.globl idt_vec_64
idt_vec_64:
	pushq $0
	pushq $64
	jmp idt_common_stub

	.globl idt_vec_65
idt_vec_65:
	pushq $0
	pushq $65
	jmp idt_common_stub

	.globl idt_vec_66
idt_vec_66:
	pushq $0
	pushq $66
	jmp idt_common_stub

	.globl idt_vec_67
idt_vec_67:
	pushq $0
	pushq $67
	jmp idt_common_stub

	.globl idt_vec_68
idt_vec_68:
	pushq $0
	pushq $68
	jmp idt_common_stub

	.globl idt_vec_69
idt_vec_69:
	pushq $0
	pushq $69
	jmp idt_common_stub

	.globl idt_vec_70
idt_vec_70:
	pushq $0
	pushq $70
	jmp idt_common_stub

	.globl idt_vec_71
idt_vec_71:
	pushq $0
	pushq $71
	jmp idt_common_stub

	.globl idt_vec_72
idt_vec_72:
	pushq $0
	pushq $72
	jmp idt_common_stub

	.globl idt_vec_73
idt_vec_73:
	pushq $0
	pushq $73
	jmp idt_common_stub

	.globl idt_vec_74
idt_vec_74:
	pushq $0
	pushq $74
	jmp idt_common_stub

	.globl idt_vec_75
idt_vec_75:
	pushq $0
	pushq $75
	jmp idt_common_stub

	.globl idt_vec_76
idt_vec_76:
	pushq $0
	pushq $76
	jmp idt_common_stub

	.globl idt_vec_77
idt_vec_77:
	pushq $0
	pushq $77
	jmp idt_common_stub

	.globl idt_vec_78
idt_vec_78:
	pushq $0
	pushq $78
	jmp idt_common_stub

	.globl idt_vec_79
idt_vec_79:
	pushq $0
	pushq $79
	jmp idt_common_stub

	.globl idt_vec_80
idt_vec_80:
	pushq $0
	pushq $80
	jmp idt_common_stub

	.globl idt_vec_81
idt_vec_81:
	pushq $0
	pushq $81
	jmp idt_common_stub

	.globl idt_vec_82
idt_vec_82:
	pushq $0
	pushq $82
	jmp idt_common_stub

	.globl idt_vec_83
idt_vec_83:
	pushq $0
	pushq $83
	jmp idt_common_stub

	.globl idt_vec_84
idt_vec_84:
	pushq $0
	pushq $84
	jmp idt_common_stub

	.globl idt_vec_85
idt_vec_85:
	pushq $0
	pushq $85
	jmp idt_common_stub

	.globl idt_vec_86
idt_vec_86:
	pushq $0
	pushq $86
	jmp idt_common_stub

	.globl idt_vec_87
idt_vec_87:
	pushq $0
	pushq $87
	jmp idt_common_stub

	.globl idt_vec_88
idt_vec_88:
	pushq $0
	pushq $88
	jmp idt_common_stub

	.globl idt_vec_89
idt_vec_89:
	pushq $0
	pushq $89
	jmp idt_common_stub

	.globl idt_vec_90
idt_vec_90:
	pushq $0
	pushq $90
	jmp idt_common_stub

	.globl idt_vec_91
idt_vec_91:
	pushq $0
	pushq $91
	jmp idt_common_stub

	.globl idt_vec_92
idt_vec_92:
	pushq $0
	pushq $92
	jmp idt_common_stub

	.globl idt_vec_93
idt_vec_93:
	pushq $0
	pushq $93
	jmp idt_common_stub

	.globl idt_vec_94
idt_vec_94:
	pushq $0
	pushq $94
	jmp idt_common_stub

	.globl idt_vec_95
idt_vec_95:
	pushq $0
	pushq $95
	jmp idt_common_stub

	.globl idt_vec_96
idt_vec_96:
	pushq $0
	pushq $96
	jmp idt_common_stub

	.globl idt_vec_97
idt_vec_97:
	pushq $0
	pushq $97
	jmp idt_common_stub

	.globl idt_vec_98
idt_vec_98:
	pushq $0
	pushq $98
	jmp idt_common_stub

	.globl idt_vec_99
idt_vec_99:
	pushq $0
	pushq $99
	jmp idt_common_stub

	.globl idt_vec_100
idt_vec_100:
	pushq $0
	pushq $100
	jmp idt_common_stub

	.globl idt_vec_101
idt_vec_101:
	pushq $0
	pushq $101
	jmp idt_common_stub

	.globl idt_vec_102
idt_vec_102:
	pushq $0
	pushq $102
	jmp idt_common_stub

	.globl idt_vec_103
idt_vec_103:
	pushq $0
	pushq $103
	jmp idt_common_stub

	.globl idt_vec_104
idt_vec_104:
	pushq $0
	pushq $104
	jmp idt_common_stub

	.globl idt_vec_105
idt_vec_105:
	pushq $0
	pushq $105
	jmp idt_common_stub

	.globl idt_vec_106
idt_vec_106:
	pushq $0
	pushq $106
	jmp idt_common_stub

	.globl idt_vec_107
idt_vec_107:
	pushq $0
	pushq $107
	jmp idt_common_stub

	.globl idt_vec_108
idt_vec_108:
	pushq $0
	pushq $108
	jmp idt_common_stub

	.globl idt_vec_109
idt_vec_109:
	pushq $0
	pushq $109
	jmp idt_common_stub

	.globl idt_vec_110
idt_vec_110:
	pushq $0
	pushq $110
	jmp idt_common_stub

	.globl idt_vec_111
idt_vec_111:
	pushq $0
	pushq $111
	jmp idt_common_stub

	.globl idt_vec_112
idt_vec_112:
	pushq $0
	pushq $112
	jmp idt_common_stub

	.globl idt_vec_113
idt_vec_113:
	pushq $0
	pushq $113
	jmp idt_common_stub

	.globl idt_vec_114
idt_vec_114:
	pushq $0
	pushq $114
	jmp idt_common_stub

	.globl idt_vec_115
idt_vec_115:
	pushq $0
	pushq $115
	jmp idt_common_stub

	.globl idt_vec_116
idt_vec_116:
	pushq $0
	pushq $116
	jmp idt_common_stub

	.globl idt_vec_117
idt_vec_117:
	pushq $0
	pushq $117
	jmp idt_common_stub

	.globl idt_vec_118
idt_vec_118:
	pushq $0
	pushq $118
	jmp idt_common_stub

	.globl idt_vec_119
idt_vec_119:
	pushq $0
	pushq $119
	jmp idt_common_stub

	.globl idt_vec_120
idt_vec_120:
	pushq $0
	pushq $120
	jmp idt_common_stub

	.globl idt_vec_121
idt_vec_121:
	pushq $0
	pushq $121
	jmp idt_common_stub

	.globl idt_vec_122
idt_vec_122:
	pushq $0
	pushq $122
	jmp idt_common_stub

	.globl idt_vec_123
idt_vec_123:
	pushq $0
	pushq $123
	jmp idt_common_stub

	.globl idt_vec_124
idt_vec_124:
	pushq $0
	pushq $124
	jmp idt_common_stub

	.globl idt_vec_125
idt_vec_125:
	pushq $0
	pushq $125
	jmp idt_common_stub

	.globl idt_vec_126
idt_vec_126:
	pushq $0
	pushq $126
	jmp idt_common_stub

	.globl idt_vec_127
idt_vec_127:
	pushq $0
	pushq $127
	jmp idt_common_stub

	.globl idt_vec_128
idt_vec_128:
	pushq $0
	pushq $128
	jmp idt_common_stub

	.globl idt_vec_129
idt_vec_129:
	pushq $0
	pushq $129
	jmp idt_common_stub

	.globl idt_vec_130
idt_vec_130:
	pushq $0
	pushq $130
	jmp idt_common_stub

	.globl idt_vec_131
idt_vec_131:
	pushq $0
	pushq $131
	jmp idt_common_stub

	.globl idt_vec_132
idt_vec_132:
	pushq $0
	pushq $132
	jmp idt_common_stub

	.globl idt_vec_133
idt_vec_133:
	pushq $0
	pushq $133
	jmp idt_common_stub

	.globl idt_vec_134
idt_vec_134:
	pushq $0
	pushq $134
	jmp idt_common_stub

	.globl idt_vec_135
idt_vec_135:
	pushq $0
	pushq $135
	jmp idt_common_stub

	.globl idt_vec_136
idt_vec_136:
	pushq $0
	pushq $136
	jmp idt_common_stub

	.globl idt_vec_137
idt_vec_137:
	pushq $0
	pushq $137
	jmp idt_common_stub

	.globl idt_vec_138
idt_vec_138:
	pushq $0
	pushq $138
	jmp idt_common_stub

	.globl idt_vec_139
idt_vec_139:
	pushq $0
	pushq $139
	jmp idt_common_stub

	.globl idt_vec_140
idt_vec_140:
	pushq $0
	pushq $140
	jmp idt_common_stub

	.globl idt_vec_141
idt_vec_141:
	pushq $0
	pushq $141
	jmp idt_common_stub

	.globl idt_vec_142
idt_vec_142:
	pushq $0
	pushq $142
	jmp idt_common_stub

	.globl idt_vec_143
idt_vec_143:
	pushq $0
	pushq $143
	jmp idt_common_stub

	.globl idt_vec_144
idt_vec_144:
	pushq $0
	pushq $144
	jmp idt_common_stub

	.globl idt_vec_145
idt_vec_145:
	pushq $0
	pushq $145
	jmp idt_common_stub

	.globl idt_vec_146
idt_vec_146:
	pushq $0
	pushq $146
	jmp idt_common_stub

	.globl idt_vec_147
idt_vec_147:
	pushq $0
	pushq $147
	jmp idt_common_stub

	.globl idt_vec_148
idt_vec_148:
	pushq $0
	pushq $148
	jmp idt_common_stub

	.globl idt_vec_149
idt_vec_149:
	pushq $0
	pushq $149
	jmp idt_common_stub

	.globl idt_vec_150
idt_vec_150:
	pushq $0
	pushq $150
	jmp idt_common_stub

	.globl idt_vec_151
idt_vec_151:
	pushq $0
	pushq $151
	jmp idt_common_stub

	.globl idt_vec_152
idt_vec_152:
	pushq $0
	pushq $152
	jmp idt_common_stub

	.globl idt_vec_153
idt_vec_153:
	pushq $0
	pushq $153
	jmp idt_common_stub

	.globl idt_vec_154
idt_vec_154:
	pushq $0
	pushq $154
	jmp idt_common_stub

	.globl idt_vec_155
idt_vec_155:
	pushq $0
	pushq $155
	jmp idt_common_stub

	.globl idt_vec_156
idt_vec_156:
	pushq $0
	pushq $156
	jmp idt_common_stub

	.globl idt_vec_157
idt_vec_157:
	pushq $0
	pushq $157
	jmp idt_common_stub

	.globl idt_vec_158
idt_vec_158:
	pushq $0
	pushq $158
	jmp idt_common_stub

	.globl idt_vec_159
idt_vec_159:
	pushq $0
	pushq $159
	jmp idt_common_stub

	.globl idt_vec_160
idt_vec_160:
	pushq $0
	pushq $160
	jmp idt_common_stub

	.globl idt_vec_161
idt_vec_161:
	pushq $0
	pushq $161
	jmp idt_common_stub

	.globl idt_vec_162
idt_vec_162:
	pushq $0
	pushq $162
	jmp idt_common_stub

	.globl idt_vec_163
idt_vec_163:
	pushq $0
	pushq $163
	jmp idt_common_stub

	.globl idt_vec_164
idt_vec_164:
	pushq $0
	pushq $164
	jmp idt_common_stub

	.globl idt_vec_165
idt_vec_165:
	pushq $0
	pushq $165
	jmp idt_common_stub

	.globl idt_vec_166
idt_vec_166:
	pushq $0
	pushq $166
	jmp idt_common_stub

	.globl idt_vec_167
idt_vec_167:
	pushq $0
	pushq $167
	jmp idt_common_stub

	.globl idt_vec_168
idt_vec_168:
	pushq $0
	pushq $168
	jmp idt_common_stub

	.globl idt_vec_169
idt_vec_169:
	pushq $0
	pushq $169
	jmp idt_common_stub

	.globl idt_vec_170
idt_vec_170:
	pushq $0
	pushq $170
	jmp idt_common_stub

	.globl idt_vec_171
idt_vec_171:
	pushq $0
	pushq $171
	jmp idt_common_stub

	.globl idt_vec_172
idt_vec_172:
	pushq $0
	pushq $172
	jmp idt_common_stub

	.globl idt_vec_173
idt_vec_173:
	pushq $0
	pushq $173
	jmp idt_common_stub

	.globl idt_vec_174
idt_vec_174:
	pushq $0
	pushq $174
	jmp idt_common_stub

	.globl idt_vec_175
idt_vec_175:
	pushq $0
	pushq $175
	jmp idt_common_stub

	.globl idt_vec_176
idt_vec_176:
	pushq $0
	pushq $176
	jmp idt_common_stub

	.globl idt_vec_177
idt_vec_177:
	pushq $0
	pushq $177
	jmp idt_common_stub

	.globl idt_vec_178
idt_vec_178:
	pushq $0
	pushq $178
	jmp idt_common_stub

	.globl idt_vec_179
idt_vec_179:
	pushq $0
	pushq $179
	jmp idt_common_stub

	.globl idt_vec_180
idt_vec_180:
	pushq $0
	pushq $180
	jmp idt_common_stub

	.globl idt_vec_181
idt_vec_181:
	pushq $0
	pushq $181
	jmp idt_common_stub

	.globl idt_vec_182
idt_vec_182:
	pushq $0
	pushq $182
	jmp idt_common_stub

	.globl idt_vec_183
idt_vec_183:
	pushq $0
	pushq $183
	jmp idt_common_stub

	.globl idt_vec_184
idt_vec_184:
	pushq $0
	pushq $184
	jmp idt_common_stub

	.globl idt_vec_185
idt_vec_185:
	pushq $0
	pushq $185
	jmp idt_common_stub

	.globl idt_vec_186
idt_vec_186:
	pushq $0
	pushq $186
	jmp idt_common_stub

	.globl idt_vec_187
idt_vec_187:
	pushq $0
	pushq $187
	jmp idt_common_stub

	.globl idt_vec_188
idt_vec_188:
	pushq $0
	pushq $188
	jmp idt_common_stub

	.globl idt_vec_189
idt_vec_189:
	pushq $0
	pushq $189
	jmp idt_common_stub

	.globl idt_vec_190
idt_vec_190:
	pushq $0
	pushq $190
	jmp idt_common_stub

	.globl idt_vec_191
idt_vec_191:
	pushq $0
	pushq $191
	jmp idt_common_stub

	.globl idt_vec_192
idt_vec_192:
	pushq $0
	pushq $192
	jmp idt_common_stub

	.globl idt_vec_193
idt_vec_193:
	pushq $0
	pushq $193
	jmp idt_common_stub

	.globl idt_vec_194
idt_vec_194:
	pushq $0
	pushq $194
	jmp idt_common_stub

	.globl idt_vec_195
idt_vec_195:
	pushq $0
	pushq $195
	jmp idt_common_stub

	.globl idt_vec_196
idt_vec_196:
	pushq $0
	pushq $196
	jmp idt_common_stub

	.globl idt_vec_197
idt_vec_197:
	pushq $0
	pushq $197
	jmp idt_common_stub

	.globl idt_vec_198
idt_vec_198:
	pushq $0
	pushq $198
	jmp idt_common_stub

	.globl idt_vec_199
idt_vec_199:
	pushq $0
	pushq $199
	jmp idt_common_stub

	.globl idt_vec_200
idt_vec_200:
	pushq $0
	pushq $200
	jmp idt_common_stub

	.globl idt_vec_201
idt_vec_201:
	pushq $0
	pushq $201
	jmp idt_common_stub

	.globl idt_vec_202
idt_vec_202:
	pushq $0
	pushq $202
	jmp idt_common_stub

	.globl idt_vec_203
idt_vec_203:
	pushq $0
	pushq $203
	jmp idt_common_stub

	.globl idt_vec_204
idt_vec_204:
	pushq $0
	pushq $204
	jmp idt_common_stub

	.globl idt_vec_205
idt_vec_205:
	pushq $0
	pushq $205
	jmp idt_common_stub

	.globl idt_vec_206
idt_vec_206:
	pushq $0
	pushq $206
	jmp idt_common_stub

	.globl idt_vec_207
idt_vec_207:
	pushq $0
	pushq $207
	jmp idt_common_stub

	.globl idt_vec_208
idt_vec_208:
	pushq $0
	pushq $208
	jmp idt_common_stub

	.globl idt_vec_209
idt_vec_209:
	pushq $0
	pushq $209
	jmp idt_common_stub

	.globl idt_vec_210
idt_vec_210:
	pushq $0
	pushq $210
	jmp idt_common_stub

	.globl idt_vec_211
idt_vec_211:
	pushq $0
	pushq $211
	jmp idt_common_stub

	.globl idt_vec_212
idt_vec_212:
	pushq $0
	pushq $212
	jmp idt_common_stub

	.globl idt_vec_213
idt_vec_213:
	pushq $0
	pushq $213
	jmp idt_common_stub

	.globl idt_vec_214
idt_vec_214:
	pushq $0
	pushq $214
	jmp idt_common_stub

	.globl idt_vec_215
idt_vec_215:
	pushq $0
	pushq $215
	jmp idt_common_stub

	.globl idt_vec_216
idt_vec_216:
	pushq $0
	pushq $216
	jmp idt_common_stub

	.globl idt_vec_217
idt_vec_217:
	pushq $0
	pushq $217
	jmp idt_common_stub

	.globl idt_vec_218
idt_vec_218:
	pushq $0
	pushq $218
	jmp idt_common_stub

	.globl idt_vec_219
idt_vec_219:
	pushq $0
	pushq $219
	jmp idt_common_stub

	.globl idt_vec_220
idt_vec_220:
	pushq $0
	pushq $220
	jmp idt_common_stub

	.globl idt_vec_221
idt_vec_221:
	pushq $0
	pushq $221
	jmp idt_common_stub

	.globl idt_vec_222
idt_vec_222:
	pushq $0
	pushq $222
	jmp idt_common_stub

	.globl idt_vec_223
idt_vec_223:
	pushq $0
	pushq $223
	jmp idt_common_stub

	.globl idt_vec_224
idt_vec_224:
	pushq $0
	pushq $224
	jmp idt_common_stub

	.globl idt_vec_225
idt_vec_225:
	pushq $0
	pushq $225
	jmp idt_common_stub

	.globl idt_vec_226
idt_vec_226:
	pushq $0
	pushq $226
	jmp idt_common_stub

	.globl idt_vec_227
idt_vec_227:
	pushq $0
	pushq $227
	jmp idt_common_stub

	.globl idt_vec_228
idt_vec_228:
	pushq $0
	pushq $228
	jmp idt_common_stub

	.globl idt_vec_229
idt_vec_229:
	pushq $0
	pushq $229
	jmp idt_common_stub

	.globl idt_vec_230
idt_vec_230:
	pushq $0
	pushq $230
	jmp idt_common_stub

	.globl idt_vec_231
idt_vec_231:
	pushq $0
	pushq $231
	jmp idt_common_stub

	.globl idt_vec_232
idt_vec_232:
	pushq $0
	pushq $232
	jmp idt_common_stub

	.globl idt_vec_233
idt_vec_233:
	pushq $0
	pushq $233
	jmp idt_common_stub

	.globl idt_vec_234
idt_vec_234:
	pushq $0
	pushq $234
	jmp idt_common_stub

	.globl idt_vec_235
idt_vec_235:
	pushq $0
	pushq $235
	jmp idt_common_stub

	.globl idt_vec_236
idt_vec_236:
	pushq $0
	pushq $236
	jmp idt_common_stub

	.globl idt_vec_237
idt_vec_237:
	pushq $0
	pushq $237
	jmp idt_common_stub

	.globl idt_vec_238
idt_vec_238:
	pushq $0
	pushq $238
	jmp idt_common_stub

	.globl idt_vec_239
idt_vec_239:
	pushq $0
	pushq $239
	jmp idt_common_stub

	.globl idt_vec_240
idt_vec_240:
	pushq $0
	pushq $240
	jmp idt_common_stub

	.globl idt_vec_241
idt_vec_241:
	pushq $0
	pushq $241
	jmp idt_common_stub

	.globl idt_vec_242
idt_vec_242:
	pushq $0
	pushq $242
	jmp idt_common_stub

	.globl idt_vec_243
idt_vec_243:
	pushq $0
	pushq $243
	jmp idt_common_stub

	.globl idt_vec_244
idt_vec_244:
	pushq $0
	pushq $244
	jmp idt_common_stub

	.globl idt_vec_245
idt_vec_245:
	pushq $0
	pushq $245
	jmp idt_common_stub

	.globl idt_vec_246
idt_vec_246:
	pushq $0
	pushq $246
	jmp idt_common_stub

	.globl idt_vec_247
idt_vec_247:
	pushq $0
	pushq $247
	jmp idt_common_stub

	.globl idt_vec_248
idt_vec_248:
	pushq $0
	pushq $248
	jmp idt_common_stub

	.globl idt_vec_249
idt_vec_249:
	pushq $0
	pushq $249
	jmp idt_common_stub

	.globl idt_vec_250
idt_vec_250:
	pushq $0
	pushq $250
	jmp idt_common_stub

	.globl idt_vec_251
idt_vec_251:
	pushq $0
	pushq $251
	jmp idt_common_stub

	.globl idt_vec_252
idt_vec_252:
	pushq $0
	pushq $252
	jmp idt_common_stub

	.globl idt_vec_253
idt_vec_253:
	pushq $0
	pushq $253
	jmp idt_common_stub

	.globl idt_vec_254
idt_vec_254:
	pushq $0
	pushq $254
	jmp idt_common_stub

	.globl idt_vec_255
idt_vec_255:
	pushq $0
	pushq $255
	jmp idt_common_stub
