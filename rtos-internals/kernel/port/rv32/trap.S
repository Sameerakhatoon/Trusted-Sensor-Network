/*
 * trap.S - RV32IMAC machine-mode trap entry for tk (spec 6.11).
 *
 * Written from the RISC-V Privileged Architecture (machine-level CSRs
 * mtvec, mepc, mcause, mstatus; MRET). Unlike the Cortex-M, the hart saves
 * nothing on a trap: this entry saves x1 and x3 to x31, mepc and mstatus on
 * the interrupted task's stack (TK-RV-02), stores sp into tk_current->sp,
 * and runs the C handler on a separate interrupt stack. Restoring is the
 * same path backwards from whatever tk_current is afterwards, so a switch is
 * just tk_current changing while the trap runs.
 *
 * Frame, word offsets from the saved sp (32 words, 128 bytes, 16-aligned):
 *   0 mepc   1 x1(ra)   2 mstatus   3..31 x3..x31
 */
    .section .text.trap
    .balign 4
    .global tk_rv_trap
tk_rv_trap:
    addi    sp, sp, -128
    sw      x1, 4(sp)
    sw      x3, 12(sp)
    sw      x4, 16(sp)
    sw      x5, 20(sp)
    sw      x6, 24(sp)
    sw      x7, 28(sp)
    sw      x8, 32(sp)
    sw      x9, 36(sp)
    sw      x10, 40(sp)
    sw      x11, 44(sp)
    sw      x12, 48(sp)
    sw      x13, 52(sp)
    sw      x14, 56(sp)
    sw      x15, 60(sp)
    sw      x16, 64(sp)
    sw      x17, 68(sp)
    sw      x18, 72(sp)
    sw      x19, 76(sp)
    sw      x20, 80(sp)
    sw      x21, 84(sp)
    sw      x22, 88(sp)
    sw      x23, 92(sp)
    sw      x24, 96(sp)
    sw      x25, 100(sp)
    sw      x26, 104(sp)
    sw      x27, 108(sp)
    sw      x28, 112(sp)
    sw      x29, 116(sp)
    sw      x30, 120(sp)
    sw      x31, 124(sp)
    csrr    t0, mepc
    sw      t0, 0(sp)
    csrr    t0, mstatus
    sw      t0, 8(sp)
    la      t0, tk_current
    lw      t1, 0(t0)
    sw      sp, 0(t1)               /* tcb->sp is the first TCB field */
    .option push
    .option norelax
    la      gp, __global_pointer$    /* the task may have used gp freely */
    .option pop
    la      sp, __isr_stack_top
    csrr    a0, mcause
    csrr    a1, mepc
    csrr    a2, mtval
    call    tk_rv_trap_c

    .global tk_rv_restore
tk_rv_restore:
    la      t0, tk_current
    lw      t1, 0(t0)
    lw      sp, 0(t1)               /* the (possibly new) task's frame */
    lw      t0, 0(sp)
    csrw    mepc, t0
    lw      t0, 8(sp)
    csrw    mstatus, t0             /* MPIE=1, MPP=M: MRET re-enables MIE */
    lw      x1, 4(sp)
    lw      x3, 12(sp)
    lw      x4, 16(sp)
    lw      x5, 20(sp)
    lw      x6, 24(sp)
    lw      x7, 28(sp)
    lw      x8, 32(sp)
    lw      x9, 36(sp)
    lw      x10, 40(sp)
    lw      x11, 44(sp)
    lw      x12, 48(sp)
    lw      x13, 52(sp)
    lw      x14, 56(sp)
    lw      x15, 60(sp)
    lw      x16, 64(sp)
    lw      x17, 68(sp)
    lw      x18, 72(sp)
    lw      x19, 76(sp)
    lw      x20, 80(sp)
    lw      x21, 84(sp)
    lw      x22, 88(sp)
    lw      x23, 92(sp)
    lw      x24, 96(sp)
    lw      x25, 100(sp)
    lw      x26, 104(sp)
    lw      x27, 108(sp)
    lw      x28, 112(sp)
    lw      x29, 116(sp)
    lw      x30, 120(sp)
    lw      x31, 124(sp)
    addi    sp, sp, 128
    mret
