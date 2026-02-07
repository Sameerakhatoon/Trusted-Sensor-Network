/* virt.ld - QEMU virt, everything in DRAM at 0x80000000 (hw/riscv/virt.c). */
OUTPUT_ARCH(riscv)
ENTRY(_start)

MEMORY
{
    RAM (rwx) : ORIGIN = 0x80000000, LENGTH = 16M
}

SECTIONS
{
    .text : {
        KEEP(*(.text.init))
        *(.text*)
        *(.rodata*)
        *(.srodata*)
        . = ALIGN(16);
    } > RAM

    .data : {
        __global_pointer$ = . + 0x800;
        *(.sdata*)
        *(.data*)
        . = ALIGN(16);
    } > RAM

    .bss (NOLOAD) : {
        __bss_start = .;
        *(.sbss*)
        *(.bss*)
        *(COMMON)
        . = ALIGN(16);
        __bss_end = .;
    } > RAM

    .stacks (NOLOAD) : {
        . = ALIGN(16);
        . += 4096;
        __main_stack_top = .;
        __isr_stack_bottom = .;
        . += 4096;
        __isr_stack_top = .;
    } > RAM
}
