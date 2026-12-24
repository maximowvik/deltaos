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

        /* Guard-страница стека (TODO 1.3.2): одна страница непосредственно
         * под стеком. exc_init_kernel_stack() снимает её с карты после
         * включения paging, поэтому рост стека в неё даёт #PF, а не тихую
         * порчу нижних BSS-данных. Выравнивание на страницу обязательно:
         * guard должен лежать в собственной странице. */
        . = ALIGN(4096);
        _stack_guard_start = .;
        . = . + 0x1000; /* 4 KiB guard-страница */

        /* Ядерный стек: 20 KiB. entry.asm ставит ESP = _stack_end
         * (верх стека; стек растёт вниз от этой точки к _stack_start).
         * Размер уменьшен с 40 -> 24 -> 20 KiB из-за роста .text/.bss
         * (btop, DRM/ABI 10.1.1, системный реестр DeltaMemObject 10.1.2);
         * 20 KiB покрывают вложенность syscall/IRQ. */
        _stack_start = .;
        . = . + 0x5000; /* 20 KiB стека */
        _stack_end = .;
    } :data

    /* Ниже EBDA/VGA (0x9F000): стек ядра должен заканчиваться до 0x9F000.
     * Временные таблицы загрузчика живут отдельно на 0x100000..0x107FFF.
     * ASSERT — после стека, иначе _stack_start уедет выше _bss_end. */
    ASSERT(_stack_end <= 0x9F000, "Kernel stack exceeds 0x9F000")

    /* Отбрасываем ненужные секции */
    /DISCARD/ :
    {
        *(.comment)
        *(.eh_frame)
        *(.note.*)
    }
}
