/* kernel/idt.c — инициализация IDT (пункт 1.1.2 TODO).
 *
 * Все 256 векторов заполнены: исключения 0..31 и IRQ 32..47 уходят
 * в общий обработчик ниже. Системные вызовы идут через MSR_LSTAR
 * (syscall/sysret), отдельный пользовательский IDT-гейт не ставится.
 *
 * Обработчик исключений не зависит от VGA: векторы 0..31 уходят в
 * kernel/exceptions.c (TODO 1.3.2) — дамп в ранний printk (пункт 1.1.4
 * TODO: debugcon 0xE9 + журнал klog) и остановка; для IRQ (векторы
 * 32..47) — диспетчеризация в kernel/irq.c (1.3.1) и iret. */

#include "idt.h"
#include "printk.h"
#include "syscall.h"
#include "exceptions.h"
#include "irq.h"
#include "sched.h"
#include "process.h"
#include "gdt.h"
#include "ap.h"
#include "lapic.h"
#include "pic.h"
#include "percpu.h"
#include "ioapic.h"

#define IDT_GATE_INT  0x8Eu /* present, DPL0, 64-bit interrupt gate */


extern void idt_vec_0(void);
extern void idt_vec_1(void);
extern void idt_vec_2(void);
extern void idt_vec_3(void);
extern void idt_vec_4(void);
extern void idt_vec_5(void);
extern void idt_vec_6(void);
extern void idt_vec_7(void);
extern void idt_vec_8(void);
extern void idt_vec_9(void);
extern void idt_vec_10(void);
extern void idt_vec_11(void);
extern void idt_vec_12(void);
extern void idt_vec_13(void);
extern void idt_vec_14(void);
extern void idt_vec_15(void);
extern void idt_vec_16(void);
extern void idt_vec_17(void);
extern void idt_vec_18(void);
extern void idt_vec_19(void);
extern void idt_vec_20(void);
extern void idt_vec_21(void);
extern void idt_vec_22(void);
extern void idt_vec_23(void);
extern void idt_vec_24(void);
extern void idt_vec_25(void);
extern void idt_vec_26(void);
extern void idt_vec_27(void);
extern void idt_vec_28(void);
extern void idt_vec_29(void);
extern void idt_vec_30(void);
extern void idt_vec_31(void);
extern void idt_vec_32(void);
extern void idt_vec_33(void);
extern void idt_vec_34(void);
extern void idt_vec_35(void);
extern void idt_vec_36(void);
extern void idt_vec_37(void);
extern void idt_vec_38(void);
extern void idt_vec_39(void);
extern void idt_vec_40(void);
extern void idt_vec_41(void);
extern void idt_vec_42(void);
extern void idt_vec_43(void);
extern void idt_vec_44(void);
extern void idt_vec_45(void);
extern void idt_vec_46(void);
extern void idt_vec_47(void);
extern void idt_vec_48(void);
extern void idt_vec_49(void);
extern void idt_vec_50(void);
extern void idt_vec_51(void);
extern void idt_vec_52(void);
extern void idt_vec_53(void);
extern void idt_vec_54(void);
extern void idt_vec_55(void);
extern void idt_vec_56(void);
extern void idt_vec_57(void);
extern void idt_vec_58(void);
extern void idt_vec_59(void);
extern void idt_vec_60(void);
extern void idt_vec_61(void);
extern void idt_vec_62(void);
extern void idt_vec_63(void);
extern void idt_vec_64(void);
extern void idt_vec_65(void);
extern void idt_vec_66(void);
extern void idt_vec_67(void);
extern void idt_vec_68(void);
extern void idt_vec_69(void);
extern void idt_vec_70(void);
extern void idt_vec_71(void);
extern void idt_vec_72(void);
extern void idt_vec_73(void);
extern void idt_vec_74(void);
extern void idt_vec_75(void);
extern void idt_vec_76(void);
extern void idt_vec_77(void);
extern void idt_vec_78(void);
extern void idt_vec_79(void);
extern void idt_vec_80(void);
extern void idt_vec_81(void);
extern void idt_vec_82(void);
extern void idt_vec_83(void);
extern void idt_vec_84(void);
extern void idt_vec_85(void);
extern void idt_vec_86(void);
extern void idt_vec_87(void);
extern void idt_vec_88(void);
extern void idt_vec_89(void);
extern void idt_vec_90(void);
extern void idt_vec_91(void);
extern void idt_vec_92(void);
extern void idt_vec_93(void);
extern void idt_vec_94(void);
extern void idt_vec_95(void);
extern void idt_vec_96(void);
extern void idt_vec_97(void);
extern void idt_vec_98(void);
extern void idt_vec_99(void);
extern void idt_vec_100(void);
extern void idt_vec_101(void);
extern void idt_vec_102(void);
extern void idt_vec_103(void);
extern void idt_vec_104(void);
extern void idt_vec_105(void);
extern void idt_vec_106(void);
extern void idt_vec_107(void);
extern void idt_vec_108(void);
extern void idt_vec_109(void);
extern void idt_vec_110(void);
extern void idt_vec_111(void);
extern void idt_vec_112(void);
extern void idt_vec_113(void);
extern void idt_vec_114(void);
extern void idt_vec_115(void);
extern void idt_vec_116(void);
extern void idt_vec_117(void);
extern void idt_vec_118(void);
extern void idt_vec_119(void);
extern void idt_vec_120(void);
extern void idt_vec_121(void);
extern void idt_vec_122(void);
extern void idt_vec_123(void);
extern void idt_vec_124(void);
extern void idt_vec_125(void);
extern void idt_vec_126(void);
extern void idt_vec_127(void);
extern void idt_vec_128(void);
extern void idt_vec_129(void);
extern void idt_vec_130(void);
extern void idt_vec_131(void);
extern void idt_vec_132(void);
extern void idt_vec_133(void);
extern void idt_vec_134(void);
extern void idt_vec_135(void);
extern void idt_vec_136(void);
extern void idt_vec_137(void);
extern void idt_vec_138(void);
extern void idt_vec_139(void);
extern void idt_vec_140(void);
extern void idt_vec_141(void);
extern void idt_vec_142(void);
extern void idt_vec_143(void);
extern void idt_vec_144(void);
extern void idt_vec_145(void);
extern void idt_vec_146(void);
extern void idt_vec_147(void);
extern void idt_vec_148(void);
extern void idt_vec_149(void);
extern void idt_vec_150(void);
extern void idt_vec_151(void);
extern void idt_vec_152(void);
extern void idt_vec_153(void);
extern void idt_vec_154(void);
extern void idt_vec_155(void);
extern void idt_vec_156(void);
extern void idt_vec_157(void);
extern void idt_vec_158(void);
extern void idt_vec_159(void);
extern void idt_vec_160(void);
extern void idt_vec_161(void);
extern void idt_vec_162(void);
extern void idt_vec_163(void);
extern void idt_vec_164(void);
extern void idt_vec_165(void);
extern void idt_vec_166(void);
extern void idt_vec_167(void);
extern void idt_vec_168(void);
extern void idt_vec_169(void);
extern void idt_vec_170(void);
extern void idt_vec_171(void);
extern void idt_vec_172(void);
extern void idt_vec_173(void);
extern void idt_vec_174(void);
extern void idt_vec_175(void);
extern void idt_vec_176(void);
extern void idt_vec_177(void);
extern void idt_vec_178(void);
extern void idt_vec_179(void);
extern void idt_vec_180(void);
extern void idt_vec_181(void);
extern void idt_vec_182(void);
extern void idt_vec_183(void);
extern void idt_vec_184(void);
extern void idt_vec_185(void);
extern void idt_vec_186(void);
extern void idt_vec_187(void);
extern void idt_vec_188(void);
extern void idt_vec_189(void);
extern void idt_vec_190(void);
extern void idt_vec_191(void);
extern void idt_vec_192(void);
extern void idt_vec_193(void);
extern void idt_vec_194(void);
extern void idt_vec_195(void);
extern void idt_vec_196(void);
extern void idt_vec_197(void);
extern void idt_vec_198(void);
extern void idt_vec_199(void);
extern void idt_vec_200(void);
extern void idt_vec_201(void);
extern void idt_vec_202(void);
extern void idt_vec_203(void);
extern void idt_vec_204(void);
extern void idt_vec_205(void);
extern void idt_vec_206(void);
extern void idt_vec_207(void);
extern void idt_vec_208(void);
extern void idt_vec_209(void);
extern void idt_vec_210(void);
extern void idt_vec_211(void);
extern void idt_vec_212(void);
extern void idt_vec_213(void);
extern void idt_vec_214(void);
extern void idt_vec_215(void);
extern void idt_vec_216(void);
extern void idt_vec_217(void);
extern void idt_vec_218(void);
extern void idt_vec_219(void);
extern void idt_vec_220(void);
extern void idt_vec_221(void);
extern void idt_vec_222(void);
extern void idt_vec_223(void);
extern void idt_vec_224(void);
extern void idt_vec_225(void);
extern void idt_vec_226(void);
extern void idt_vec_227(void);
extern void idt_vec_228(void);
extern void idt_vec_229(void);
extern void idt_vec_230(void);
extern void idt_vec_231(void);
extern void idt_vec_232(void);
extern void idt_vec_233(void);
extern void idt_vec_234(void);
extern void idt_vec_235(void);
extern void idt_vec_236(void);
extern void idt_vec_237(void);
extern void idt_vec_238(void);
extern void idt_vec_239(void);
extern void idt_vec_240(void);
extern void idt_vec_241(void);
extern void idt_vec_242(void);
extern void idt_vec_243(void);
extern void idt_vec_244(void);
extern void idt_vec_245(void);
extern void idt_vec_246(void);
extern void idt_vec_247(void);
extern void idt_vec_248(void);
extern void idt_vec_249(void);
extern void idt_vec_250(void);
extern void idt_vec_251(void);
extern void idt_vec_252(void);
extern void idt_vec_253(void);
extern void idt_vec_254(void);
extern void idt_vec_255(void);

typedef void (*idt_handler_t)(void);

static const idt_handler_t idt_stubs[256] = {
    idt_vec_0,
    idt_vec_1,
    idt_vec_2,
    idt_vec_3,
    idt_vec_4,
    idt_vec_5,
    idt_vec_6,
    idt_vec_7,
    idt_vec_8,
    idt_vec_9,
    idt_vec_10,
    idt_vec_11,
    idt_vec_12,
    idt_vec_13,
    idt_vec_14,
    idt_vec_15,
    idt_vec_16,
    idt_vec_17,
    idt_vec_18,
    idt_vec_19,
    idt_vec_20,
    idt_vec_21,
    idt_vec_22,
    idt_vec_23,
    idt_vec_24,
    idt_vec_25,
    idt_vec_26,
    idt_vec_27,
    idt_vec_28,
    idt_vec_29,
    idt_vec_30,
    idt_vec_31,
    idt_vec_32,
    idt_vec_33,
    idt_vec_34,
    idt_vec_35,
    idt_vec_36,
    idt_vec_37,
    idt_vec_38,
    idt_vec_39,
    idt_vec_40,
    idt_vec_41,
    idt_vec_42,
    idt_vec_43,
    idt_vec_44,
    idt_vec_45,
    idt_vec_46,
    idt_vec_47,
    idt_vec_48,
    idt_vec_49,
    idt_vec_50,
    idt_vec_51,
    idt_vec_52,
    idt_vec_53,
    idt_vec_54,
    idt_vec_55,
    idt_vec_56,
    idt_vec_57,
    idt_vec_58,
    idt_vec_59,
    idt_vec_60,
    idt_vec_61,
    idt_vec_62,
    idt_vec_63,
    idt_vec_64,
    idt_vec_65,
    idt_vec_66,
    idt_vec_67,
    idt_vec_68,
    idt_vec_69,
    idt_vec_70,
    idt_vec_71,
    idt_vec_72,
    idt_vec_73,
    idt_vec_74,
    idt_vec_75,
    idt_vec_76,
    idt_vec_77,
    idt_vec_78,
    idt_vec_79,
    idt_vec_80,
    idt_vec_81,
    idt_vec_82,
    idt_vec_83,
    idt_vec_84,
    idt_vec_85,
    idt_vec_86,
    idt_vec_87,
    idt_vec_88,
    idt_vec_89,
    idt_vec_90,
    idt_vec_91,
    idt_vec_92,
    idt_vec_93,
    idt_vec_94,
    idt_vec_95,
    idt_vec_96,
    idt_vec_97,
    idt_vec_98,
    idt_vec_99,
    idt_vec_100,
    idt_vec_101,
    idt_vec_102,
    idt_vec_103,
    idt_vec_104,
    idt_vec_105,
    idt_vec_106,
    idt_vec_107,
    idt_vec_108,
    idt_vec_109,
    idt_vec_110,
    idt_vec_111,
    idt_vec_112,
    idt_vec_113,
    idt_vec_114,
    idt_vec_115,
    idt_vec_116,
    idt_vec_117,
    idt_vec_118,
    idt_vec_119,
    idt_vec_120,
    idt_vec_121,
    idt_vec_122,
    idt_vec_123,
    idt_vec_124,
    idt_vec_125,
    idt_vec_126,
    idt_vec_127,
    idt_vec_128,
    idt_vec_129,
    idt_vec_130,
    idt_vec_131,
    idt_vec_132,
    idt_vec_133,
    idt_vec_134,
    idt_vec_135,
    idt_vec_136,
    idt_vec_137,
    idt_vec_138,
    idt_vec_139,
    idt_vec_140,
    idt_vec_141,
    idt_vec_142,
    idt_vec_143,
    idt_vec_144,
    idt_vec_145,
    idt_vec_146,
    idt_vec_147,
    idt_vec_148,
    idt_vec_149,
    idt_vec_150,
    idt_vec_151,
    idt_vec_152,
    idt_vec_153,
    idt_vec_154,
    idt_vec_155,
    idt_vec_156,
    idt_vec_157,
    idt_vec_158,
    idt_vec_159,
    idt_vec_160,
    idt_vec_161,
    idt_vec_162,
    idt_vec_163,
    idt_vec_164,
    idt_vec_165,
    idt_vec_166,
    idt_vec_167,
    idt_vec_168,
    idt_vec_169,
    idt_vec_170,
    idt_vec_171,
    idt_vec_172,
    idt_vec_173,
    idt_vec_174,
    idt_vec_175,
    idt_vec_176,
    idt_vec_177,
    idt_vec_178,
    idt_vec_179,
    idt_vec_180,
    idt_vec_181,
    idt_vec_182,
    idt_vec_183,
    idt_vec_184,
    idt_vec_185,
    idt_vec_186,
    idt_vec_187,
    idt_vec_188,
    idt_vec_189,
    idt_vec_190,
    idt_vec_191,
    idt_vec_192,
    idt_vec_193,
    idt_vec_194,
    idt_vec_195,
    idt_vec_196,
    idt_vec_197,
    idt_vec_198,
    idt_vec_199,
    idt_vec_200,
    idt_vec_201,
    idt_vec_202,
    idt_vec_203,
    idt_vec_204,
    idt_vec_205,
    idt_vec_206,
    idt_vec_207,
    idt_vec_208,
    idt_vec_209,
    idt_vec_210,
    idt_vec_211,
    idt_vec_212,
    idt_vec_213,
    idt_vec_214,
    idt_vec_215,
    idt_vec_216,
    idt_vec_217,
    idt_vec_218,
    idt_vec_219,
    idt_vec_220,
    idt_vec_221,
    idt_vec_222,
    idt_vec_223,
    idt_vec_224,
    idt_vec_225,
    idt_vec_226,
    idt_vec_227,
    idt_vec_228,
    idt_vec_229,
    idt_vec_230,
    idt_vec_231,
    idt_vec_232,
    idt_vec_233,
    idt_vec_234,
    idt_vec_235,
    idt_vec_236,
    idt_vec_237,
    idt_vec_238,
    idt_vec_239,
    idt_vec_240,
    idt_vec_241,
    idt_vec_242,
    idt_vec_243,
    idt_vec_244,
    idt_vec_245,
    idt_vec_246,
    idt_vec_247,
    idt_vec_248,
    idt_vec_249,
    idt_vec_250,
    idt_vec_251,
    idt_vec_252,
    idt_vec_253,
    idt_vec_254,
    idt_vec_255
};

struct idt_entry {
    uint16_t off_lo;
    uint16_t sel;
    uint8_t  ist;
    uint8_t  type; /* 0x8E: present, ring 0, 64-bit interrupt gate */
    uint16_t off_mid;
    uint32_t off_hi;
    uint32_t zero;
} __attribute__((packed));

static struct idt_entry idt[256];
static struct {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed)) idtr;

static void idt_set_gate_type(unsigned i, void *handler, uint8_t type)
{
    uint64_t h = (uint64_t)(uintptr_t)handler;
    idt[i].off_lo = (uint16_t)(h & 0xFFFF);
    idt[i].sel = GDT_SEL_RING0_CODE;
    idt[i].ist = 0;
    idt[i].type = type;
    idt[i].off_mid = (uint16_t)((h >> 16) & 0xFFFF);
    idt[i].off_hi = (uint32_t)((h >> 32) & 0xFFFFFFFFu);
    idt[i].zero = 0;
}

void idt_load(void)
{
    __asm__ volatile("lidt %0" : : "m"(idtr) : "memory");
}

void idt_init(void)
{
    unsigned i;
    for (i = 0; i < 256; i++)
        idt_set_gate_type(i, (void *)idt_stubs[i], IDT_GATE_INT);
    /* Вектор 0x80 — обычный DPL0-стаб, как и остальные неиспользуемые
     * векторы; системные вызовы обслуживает MSR_LSTAR -> syscall_entry. */
    idtr.limit = (uint16_t)(sizeof(idt) - 1);
    idtr.base = (uint64_t)(uintptr_t)idt;
    idt_load();
}

void idt_configure_ist(void)
{
    /* TSS.ist[0..2] -> IST1..IST3 (см. этап 5). */
    idt[2].ist = 2;  /* NMI */
    idt[8].ist = 1;  /* double fault */
    idt[18].ist = 3; /* machine check */
}

void idt_exception_handler(uint32_t vector, uint32_t err_code, uint64_t *regs)
{
    uint64_t cr2 = 0;

    if (vector == SCHED_YIELD_VECTOR) {
        /* Кооперативный yield (int 0x81): тот же кадр pushal, что и у
         * IRQ, поэтому переключение идёт через общий iret-путь. */
        sched_handle_yield_trap(regs);
        return;
    }
    if (vector == LAPIC_TLB_VECTOR) {
        smp_tlb_shootdown_handler();
        lapic_eoi();
        return;
    }
    if (vector == LAPIC_TEST_VECTOR) {
        smp_test_ipi_handler();
        lapic_eoi();
        return;
    }
    if (vector == LAPIC_RESCHED_VECTOR) {
        lapic_eoi();
        sched_handle_resched_trap(regs);
        return;
    }
    if (vector >= 32 && vector < 48) {
        uint8_t irq = (uint8_t)(vector - 32);
        /* IRQ 0..15: диспетчеризация в kernel/irq.c (пункт 1.3.1). */
        if (!ioapic_active() && (irq == 7u || irq == 15u)) {
            int sp = pic_irq_spurious_action(irq);
            if (sp) {
                /* Spurious IRQ7 не требует EOI; spurious IRQ15 требует
                 * EOI только master PIC (каскадный IRQ2). */
                if (sp == 2)
                    pic_send_eoi(0);
                return;
            }
        }
        if (vector == 32) {
            /* EOI до любых действий обработчика: иначе при потере EOI
             * PIC держит IRQ0 in-service и BSP навсегда остаётся без тиков.
             * На BSP вектор 32 — PIC IRQ0 (LAPIC timer на BSP не запущен);
             * на AP — локальный LAPIC timer. LAPIC ISR для ExtINT-доставки
             * тоже выставляет бит 32, поэтому ориентируемся на delta_cpu_id. */
            if (delta_cpu_id() == 0u && !ioapic_active())
                pic_send_eoi(0);
            else
                lapic_eoi();
            sched_set_irq_frame(regs);
        }
        irq_handler_entry(irq);
        return;
    }
    if (vector == LAPIC_SPURIOUS_VECTOR) {
        /* Spurious interrupt LAPIC: EOI не требуется. */
        return;
    }
    if (vector >= 48) {
        /* Прочие векторы выше IRQ (48..255): просто возвращаемся
         * через iret общего стаба, без логирования и без EOI. */
        return;
    }
    /* Исключения 0..31 — в kernel/exceptions.c (TODO 1.3.2): #PF там же
     * разрешает CoW-записи (1.2.2) возвратом EXC_RESUMED; исключения из
     * ring3 завершают процесс (EXC_USER_FAULT) без kernel panic;
     * остальное — дамп регистров в klog и остановка. CR2 нужен для #PF. */
    if (vector == EXC_VEC_PAGE_FAULT)
        __asm__ volatile("mov %%cr2, %0" : "=r"(cr2));
    {
        exc_result_t res = exc_dispatch(vector, err_code, regs, cr2);
        if (res == EXC_RESUMED)
            return;
        if (res == EXC_USER_FAULT)
            proc_user_fault_current(vector, err_code, cr2);
    }
    /* exc_dispatch уже остановил CPU; цикл — страховка на случай возврата. */
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}
