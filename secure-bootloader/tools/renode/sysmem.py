# SPDX-License-Identifier: Apache-2.0
# Renode Python peripheral: STM32F407 system memory 0x1FFF7800 to 0x1FFF7A3F
# (RM0090 s3.8 OTP and s39 device electronic signature). Loaded by
# test/renode/common.resource. It models, it does not emulate silicon:
#   0x000-0x1FF OTP data, 16 blocks of 32 bytes: programming only clears
#               bits; a block whose lock byte is not 0xFF ignores writes
#   0x200-0x20F OTP lock bytes
#   0x210-0x21B 96-bit unique ID (fixed test value 0x30..0x3B)
#   0x222       flash size in KB: 1024
#   0x22A       VREFINT_CAL: 1501 (1.21 V at VDDA 3.3 V)
# The stock platform maps nothing here, so the HW_ID check read a flash size
# of 0 and refused every image. State lives in sys so it survives a machine
# reset, as OTP survives power cycles.
import sys

if request.IsInit:
    if not hasattr(sys, "tsn_sysmem"):
        m = [0xFF] * 0x240
        for i in range(12):
            m[0x210 + i] = 0x30 + i
        m[0x222] = 0x00
        m[0x223] = 0x04
        m[0x22A] = 1501 & 0xFF
        m[0x22B] = 1501 >> 8
        sys.tsn_sysmem = m
else:
    m = sys.tsn_sysmem
    t = str(request.Type)
    if "Byte" in t:
        n = 1
    elif "Double" in t:
        n = 4
    elif "Word" in t:
        n = 2
    else:
        n = 4
    o = request.Offset
    if request.IsRead:
        v = 0
        for i in range(n):
            if o + i < 0x240:
                v |= m[o + i] << (8 * i)
        request.Value = v
    elif request.IsWrite:
        for i in range(n):
            a = o + i
            b = (request.Value >> (8 * i)) & 0xFF
            if a < 0x200 and m[0x200 + a // 32] != 0xFF:
                continue
            if a < 0x210:
                m[a] = m[a] & b
