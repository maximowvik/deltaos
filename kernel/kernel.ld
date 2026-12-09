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
    } :data

    /* Должно совпадать с KERNEL_LIMIT (boot/layout.inc), стек выше. */
    ASSERT(_bss_end <= 0x80000, "Kernel exceeds boot memory limit")

    /* Отбрасываем ненужные секции */
    /DISCARD/ :
    {
        *(.comment)
        *(.eh_frame)
        *(.note.*)
    }
}
