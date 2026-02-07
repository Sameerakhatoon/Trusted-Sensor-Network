/* stm32f407_tk.ld - tk demos: flash from 0x08000000 (no bootloader), data in
 * SRAM1, stacks in SRAM1 too (the product puts them in CCM). SRAM2's top
 * 2 KB (0x2001F800) stays unused, as the memory map contract requires. */
ENTRY(Reset_Handler)

MEMORY
{
    FLASH (rx) : ORIGIN = 0x08000000, LENGTH = 1024K
    RAM  (rwx) : ORIGIN = 0x20000000, LENGTH = 126K   /* ends at 0x2001F800 */
}

SECTIONS
{
    .text : {
        KEEP(*(.vectors))
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
    } > FLASH

    .ARM.exidx : { *(.ARM.exidx*) } > FLASH

    _sidata = LOADADDR(.data);
    .data : {
        _sdata = .;
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT > FLASH

    .bss (NOLOAD) : {
        _sbss = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM

    .msp (NOLOAD) : {
        . = ALIGN(8);
        __msp_limit = .;
        . += 4096;
        __msp_top = .;
    } > RAM
}
