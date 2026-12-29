/* Linker script for DeltaOS user programs (loaded by kernel/elf.c).
 * Programs are linked at 0x400000 (PROG_BASE in kernel/elf.c); the
 * loader maps PT_LOAD segments there and jumps to the ELF entry
 * point (_start from crt0.S). One flat loadable image is enough:
 * code+rodata first, then data, then BSS (zeroed by the loader).
 * A program may override it with its own program.ld. */

ENTRY(_start)

PHDRS
{
    text PT_LOAD FLAGS(5); /* R-X */
    data PT_LOAD FLAGS(6); /* RW- */
}

SECTIONS
{
    . = 0x400000;

    .text : ALIGN(16)
    {
        *(.text)
        *(.text.*)
        *(.rodata)
        *(.rodata.*)
    } :text

    /* W^X: данные начинаются на отдельной странице, чтобы RX-сегмент
     * кода и RW-сегмент данных не делили одну PTE. */
    . = ALIGN(4096);

    .data : ALIGN(16)
    {
        *(.data)
        *(.data.*)
    } :data

    .bss : ALIGN(16)
    {
        *(COMMON)
        *(.bss)
        *(.bss.*)
    } :data

    /DISCARD/ :
    {
        *(.comment)
        *(.eh_frame)
        *(.note.*)
    }
}
