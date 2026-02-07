/* crt0.S - reset entry on QEMU virt (riscv32, -bios none): hart 0 starts at
 * 0x80000000 in machine mode. Other harts park. */
    .section .text.init
    .global _start
_start:
    csrr    t0, mhartid
    bnez    t0, park
    .option push
    .option norelax
    la      gp, __global_pointer$
    .option pop
    la      sp, __main_stack_top
    csrw    mie, zero
    csrci   mstatus, 8              /* MIE off until the kernel starts */
    la      t0, __bss_start
    la      t1, __bss_end
1:  bgeu    t0, t1, 2f
    sw      zero, 0(t0)
    addi    t0, t0, 4
    j       1b
2:  call    main
park:
    wfi
    j       park
