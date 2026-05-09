# CAN bit timing

The CAN link is classic CAN 2.0B at 500 kbit/s with 11-bit identifiers and
120 ohm at both bus ends (shared contract in `00-index.md`). This page
gives the bit timing arithmetic for both ends (CAN-LNK-02, spec section
6.6). The gateway values are calculated, not yet read back: the readback
happens at milestone M2 on the board (Mh, T-HIL-15, pending hardware).

## Terms

A bit is divided into time quanta (tq): one sync segment, a propagation
segment, phase segment 1 and phase segment 2. The bus is sampled at the end
of phase segment 1; the sample point is the fraction of the bit before it.
Resynchronisation can lengthen phase 1 or shorten phase 2 by up to SJW tq
(ISO 11898-1).

## Gateway: AM3358 DCAN1

| Quantity | Value | Source |
|---|---|---|
| DCAN functional clock | 24 MHz, `sys_clkin_ck` | `am33xx-l4.dtsi` (`dcan1` node); BBB crystal; confirm in `/sys/kernel/debug/clk/clk_summary` |
| Cycles per bit | 24,000,000 / 500,000 = 48 | |
| Prescaler (BRP) | 3 | |
| tq | 3 / 24 MHz = 125 ns | |
| tq per bit | 48 / 3 = 16 | |
| Segments | 1 sync + 13 (prop + phase 1) + 2 (phase 2) | |
| Sample point | (1 + 13) / 16 = 87.5% | |
| SJW | expected 1 tq | kernel default when none is given |

Why BRP 3: with BRP 2 a bit is 24 tq, and the DCAN's TSEG1 maximum of 16
leaves phase 2 at 7 tq, a sample point near 71%. BRP 6 with 8 tq
(1 + 6 + 1) also reaches 87.5%, with a coarser tq. The kernel's bit-timing
calculator (`CONFIG_CAN_CALC_BITTIMING=y`) tries the largest number of tq
first, so BRP 3 with 16 tq is the expected choice, and it is expected to
split the 13 tq as prop-seg 6 and phase-seg1 7. These are expectations; the
readback decides.

How it is set (`/usr/libexec/gw-can-up`, started by `gw-can@can0.service`):

```
ip link set can0 type can bitrate 500000 sample-point 0.875 restart-ms 100 berr-reporting on
ip link set can0 txqueuelen 128
ip link set can0 up
ip -details -statistics link show can0
```

Note: if the driver refuses that line, `gw-can-up` retries with only
`bitrate 500000 restart-ms 100`, which drops the sample point and
`berr-reporting` silently. The readback below must therefore confirm
`sample-point 0.875` and `berr-reporting` on the board, not only that
`can0` came up.

## Node: STM32F407 bxCAN (repos 1 and 3)

| Quantity | Value | Source |
|---|---|---|
| CAN clock | APB1, 42 MHz | node clock tree (repo 1) |
| Cycles per bit | 42,000,000 / 500,000 = 84 | |
| bxCAN limits | 1 + BS1 (1 to 16) + BS2 (1 to 8), so 8 to 25 tq per bit | RM0090, bxCAN bit timing |
| Prescaler | 6 | |
| tq | 6 / 42 MHz, about 142.9 ns | |
| tq per bit | 84 / 6 = 14 | |
| Segments | 1 sync + 11 (BS1) + 2 (BS2) | |
| Sample point | (1 + 11) / 14, about 85.7% | |
| SJW | 1 tq | |
| BTR | 0x001A0005 (BRP field 5, TS1 field 10, TS2 field 1, SJW field 0) | shared contract |

Why not 87.5%: 84 is not divisible by 16, so 16 tq per bit is impossible.
The integer choices are 21 tq (BRP 4, best sample point 81.0%), 14 tq
(BRP 6: 85.7% or 92.9%) and 12 tq (BRP 7: 83.3% or 91.7%). 85.7% is the
closest to the CiA recommendation of about 87.5% at 500 kbit/s.

## Comparing the two ends

| | Gateway | Node |
|---|---|---|
| tq | 125 ns | about 142.9 ns |
| tq per bit | 16 | 14 |
| Sample point | 87.5% | 85.7% |
| Phase 2 | 2 tq = 250 ns | 2 tq, about 286 ns |
| SJW | 1 tq (expected) | 1 tq |

The sample points differ by about 1.8 percentage points. On a short bench
bus this is accepted in the shared contract; both values are recorded here
as CAN-LNK-02 requires.

Oscillator tolerance, from the standard bit timing conditions (the
tolerance df each node's clock may have):

- df <= SJW / (20 x tq per bit): gateway 1 / 320, about 0.31%; node
  1 / 280, about 0.36%.
- df <= min(phase 1, phase 2) / (2 x (13 x tq per bit - phase 2)): gateway
  2 / 412, about 0.49%; node 2 / 360, about 0.56% (taking BS2 as the
  smaller phase).

The tighter limit is about 0.31%. Both boards clock CAN from crystals
(24 MHz on the BBB, the F407 Discovery's 8 MHz HSE through the PLL), whose
tolerance is far smaller. This is arithmetic, not a measurement.

## Readback on the board (T-HIL-15, pending hardware)

Fill in from `ip -details link show can0` after `gw-can@can0` has run:

| Field | Expected | Read back |
|---|---|---|
| bitrate | 500000 | |
| sample-point | 0.875 | |
| tq (ns) | 125 | |
| prop-seg | 6 | |
| phase-seg1 | 7 | |
| phase-seg2 | 2 | |
| sjw | 1 | |
| brp | 3 | |
| clock (Hz) | 24000000 | |
| restart-ms | 100 | |
| berr-reporting | on | |

Then:

- Measure 60 ohm between CANH and CANL with everything powered off.
- Capture a frame on the DCAN1 TX and RX pins (T-LA-01) and the
  differential levels (T-LA-03); see `test/captures/README.md`.
- Check the AM335x silicon errata (SPRZ360) for DCAN advisories that apply
  to the bench's silicon revision and list them here.

## References

- Spec 04, sections 4.3 and 6.6; repo 2 spec section 6.12 (gotcha 4).
- ISO 11898-1 (bit timing); CiA recommendations for sample points.
- TI AM335x TRM (SPRUH73), DCAN chapter; ST RM0090, bxCAN chapter.
- Linux 7.3.4 `drivers/net/can/dev/calc_bittiming.c`,
  `drivers/net/can/c_can/`.
