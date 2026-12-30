/* kernel.ld - скрипт линковки ядра deltaos */

ENTRY(_start)

PHDRS {
    text PT_LOAD FLAGS(5); /* R-X */
    data PT_LOAD FLAGS(6); /* RW- */
}

SECTIONS
{
    /* Ядро загружается по адресу 0x10000 (выше загрузчика на 0x8000) */
    . = 0x10000;

    /* Точка входа должна быть первой */
    .text : ALIGN(16)
    {
        *(.text)          /* Весь код */
        *(.text.*)
        _code_end = .;    /* конец исполняемого кода: граница для stack trace BSOD */
        *(.rodata)        /* read-only данные — рядом с кодом, чтобы образ был компактным */
        *(.rodata.*)
    } :text

    /* Секция инициализированных данных */
    .data : ALIGN(16)
    {
        *(.data)
        *(.data.*)
    } :data

    /* Секция неинициализированных данных (BSS).
     * В плоском бинарнике (objcopy -O binary) BSS отсутствует,
     * поэтому entry.asm обнуляет её по символам _bss_start/_bss_end. */
    .bss : ALIGN(16)
    {
        _bss_start = .;
        *(COMMON)
        *(.bss)
        *(.bss.*)
        . = ALIGN(4);
        _bss_end = .;

        /* Bootstrap-стек для entry -> main's early path (до включения
         * paging/кучи). Статический стек необходим физически: entry.asm
         * не может запустить main() без стека. После рефактора .bss
         * (fs.c/devfs.c -> heap) размер увеличен до 16 KiB;
         * рантайм-стек для остальной работы позднее выделяется в
         * рантайме (per-task стеки в kstack.c). */
        . = ALIGN(4096);
        _bootstrap_stack_end = . + 0x4000; /* 16 KiB bootstrap (после рефактора .bss) */
        . = _bootstrap_stack_end;
    } :data

    /* Ниже EBDA/VGA (0x9F000): стек ядра должен заканчиваться до 0x9F000.
     * Временные таблицы загрузчика живут отдельно на 0x100000..0x107FFF.
     * ASSERT — после стека, иначе _stack_start уедет выше _bss_end. */
    ASSERT(_bootstrap_stack_end <= 0x9F000, "Bootstrap stack exceeds 0x9F000")

    /* Отбрасываем ненужные секции */
    /DISCARD/ :
    {
        *(.comment)
        *(.eh_frame)
        *(.note.*)
    }
}
