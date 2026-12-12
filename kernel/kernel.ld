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

        /* Ядерный стек: 64 KiB. entry.asm ставит ESP = _stack_start
         * (верх стека; стек растёт вниз от этой точки). */
        _stack_start = .;
        . = . + 0x10000; /* 64 KiB стека */
        _stack_end = .;
    } :data

    /* Должно совпадать с KERNEL_LIMIT (boot/layout.inc), стек выше.
     * ASSERT — после стека, иначе _stack_start уедет выше _bss_end. */
    ASSERT(_stack_end <= 0x90000, "Kernel stack exceeds 0x90000")

    /* Отбрасываем ненужные секции */
    /DISCARD/ :
    {
        *(.comment)
        *(.eh_frame)
        *(.note.*)
    }
}
