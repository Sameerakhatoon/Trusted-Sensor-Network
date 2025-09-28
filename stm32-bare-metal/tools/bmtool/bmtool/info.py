# SPDX-License-Identifier: Apache-2.0
"""GET_INFO reply parser (layout in apps/common/bm_core_cmds.c)."""
import struct

from .protocol import RESET_CAUSES

REV_LETTERS = {0x1000: "A", 0x1001: "Z", 0x1003: "1", 0x1007: "2", 0x100F: "Y or 4", 0x101F: "5 or 6"}
CLOCK = {0: "HSE 168 MHz", 1: "HSI 168 MHz (degraded)", 2: "HSI 16 MHz (PLL failed)"}
ACC = {0: "none", 1: "LIS3DSH", 2: "LIS302DL", 3: "unknown"}
RTC = {0: "none", 1: "LSE", 2: "LSI"}


def parse_info(b: bytes) -> dict:
    i = 0
    ver = b[i]
    i += 1
    n = b[i]
    i += 1
    version = b[i:i + n].decode(errors="replace")
    i += n
    build_id = b[i:i + 20].hex()
    i += 20
    (idcode,) = struct.unpack_from("<I", b, i)
    i += 4
    cause = b[i]
    i += 1
    (csr,) = struct.unpack_from("<I", b, i)
    i += 4
    sw_reason = b[i]
    i += 1
    (uptime,) = struct.unpack_from("<I", b, i)
    i += 4
    clk, acc, rtc = b[i], b[i + 1], b[i + 2]
    i += 3
    crash_count, boot_count = struct.unpack_from("<II", b, i)
    i += 8
    bor, safe = b[i], b[i + 1]
    i += 2
    (css,) = struct.unpack_from("<I", b, i)
    i += 4
    # Appended fields: present only when the firmware is new enough.
    extra = {}
    if len(b) >= i + 4:
        (extra["dbgmcu_cr"],) = struct.unpack_from("<I", b, i)
        i += 4
    rev = idcode >> 16
    return {
        "info_version": ver,
        "version": version,
        "build_id": build_id,
        "dev_id": idcode & 0xFFF,
        "rev_id": rev,
        "revision": REV_LETTERS.get(rev, "unknown"),
        "reset_cause": RESET_CAUSES[cause] if cause < len(RESET_CAUSES) else str(cause),
        "rcc_csr": csr,
        "sw_reason": sw_reason,
        "uptime_ms": uptime,
        "clock": CLOCK.get(clk, str(clk)),
        "accelerometer": ACC.get(acc, str(acc)),
        "rtc_source": RTC.get(rtc, str(rtc)),
        "crash_count": crash_count,
        "boot_count": boot_count,
        "bor_level": bor,
        "safe_mode": bool(safe),
        "css_events": css,
        **extra,
    }
