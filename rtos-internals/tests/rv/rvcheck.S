/*
 * rvcheck.S - T-RV-02 helper. Load x1 and x3..x30 from a pattern, spin with
 * x31 as the counter so timer traps and switches land in the middle, then
 * write every register out. pat[k] belongs to x(k+1); x2 (sp) is skipped and
 * x31 must read 0 (the finished counter).
 *
 * void rv_reg_check(const uint32_t pat[31], uint32_t out[31], uint32_t spin)
 */
    .text
    .global rv_reg_check
rv_reg_check:
    addi    sp, sp, -192
    sw      ra, 0(sp)
    sw      gp, 4(sp)
    sw      tp, 8(sp)
    sw      s0, 12(sp)
    sw      s1, 16(sp)
    sw      s2, 20(sp)
    sw      s3, 24(sp)
    sw      s4, 28(sp)
    sw      s5, 32(sp)
    sw      s6, 36(sp)
    sw      s7, 40(sp)
    sw      s8, 44(sp)
    sw      s9, 48(sp)
    sw      s10, 52(sp)
    sw      s11, 56(sp)
    sw      a1, 60(sp)              /* out */
    mv      x31, a2                 /* spin counter */
    lw      x1, 0(a0)
    lw      x3, 8(a0)
    lw      x4, 12(a0)
    lw      x5, 16(a0)
    lw      x6, 20(a0)
    lw      x7, 24(a0)
    lw      x8, 28(a0)
    lw      x9, 32(a0)
    lw      x11, 40(a0)
    lw      x12, 44(a0)
    lw      x13, 48(a0)
    lw      x14, 52(a0)
    lw      x15, 56(a0)
    lw      x16, 60(a0)
    lw      x17, 64(a0)
    lw      x18, 68(a0)
    lw      x19, 72(a0)
    lw      x20, 76(a0)
    lw      x21, 80(a0)
    lw      x22, 84(a0)
    lw      x23, 88(a0)
    lw      x24, 92(a0)
    lw      x25, 96(a0)
    lw      x26, 100(a0)
    lw      x27, 104(a0)
    lw      x28, 108(a0)
    lw      x29, 112(a0)
    lw      x30, 116(a0)
    lw      x10, 36(a0)             /* a0 last: it was the pointer */
1:  beqz    x31, 2f
    addi    x31, x31, -1
    j       1b
2:  sw      x1, 64(sp)
    sw      x3, 72(sp)
    sw      x4, 76(sp)
    sw      x5, 80(sp)
    sw      x6, 84(sp)
    sw      x7, 88(sp)
    sw      x8, 92(sp)
    sw      x9, 96(sp)
    sw      x10, 100(sp)
    sw      x11, 104(sp)
    sw      x12, 108(sp)
    sw      x13, 112(sp)
    sw      x14, 116(sp)
    sw      x15, 120(sp)
    sw      x16, 124(sp)
    sw      x17, 128(sp)
    sw      x18, 132(sp)
    sw      x19, 136(sp)
    sw      x20, 140(sp)
    sw      x21, 144(sp)
    sw      x22, 148(sp)
    sw      x23, 152(sp)
    sw      x24, 156(sp)
    sw      x25, 160(sp)
    sw      x26, 164(sp)
    sw      x27, 168(sp)
    sw      x28, 172(sp)
    sw      x29, 176(sp)
    sw      x30, 180(sp)
    sw      x31, 184(sp)
    lw      t0, 60(sp)              /* out */
    addi    t1, sp, 64
    li      t2, 31
3:  lw      t3, 0(t1)
    sw      t3, 0(t0)
    addi    t0, t0, 4
    addi    t1, t1, 4
    addi    t2, t2, -1
    bnez    t2, 3b
    lw      ra, 0(sp)
    lw      gp, 4(sp)
    lw      tp, 8(sp)
    lw      s0, 12(sp)
    lw      s1, 16(sp)
    lw      s2, 20(sp)
    lw      s3, 24(sp)
    lw      s4, 28(sp)
    lw      s5, 32(sp)
    lw      s6, 36(sp)
    lw      s7, 40(sp)
    lw      s8, 44(sp)
    lw      s9, 48(sp)
    lw      s10, 52(sp)
    lw      s11, 56(sp)
    addi    sp, sp, 192
    ret
