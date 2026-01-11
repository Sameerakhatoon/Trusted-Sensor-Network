# Emulator versus hardware

Every place where Renode (1.17.0) and the STM32F407 Discovery differ, or are expected to differ, and
what this repo does about it. Rule: fix the model, never the firmware (05-emulator-first-plan.md
rule 2); a difference that cannot be modelled is isolated in hal/ and listed here.

## Known gaps, from the specification

| Area | Renode | Silicon | What covers it |
|---|---|---|---|
| CCM | added by repo 1's overlay | 64 KB at 0x10000000, D-bus only | overlay |
| OTP | absent in the stock platform | 512 bytes one-time programmable + lock block | `tools/renode/sysmem.py` models program-only bits and lock bytes; HIL-17 on block 15 |
| Option bytes | flash controller maps them; RDP and WRP not enforced | RDP levels block debug access, WRP blocks erase | protect.c decoding is unit-tested (UT-40); HIL-12, HIL-14, HIL-19 |
| RCC_CSR reset flags | constant in the stock model | accumulate until RMVF | repo 1's model hooks (bm_models.resc) |
| Flash timing | writes and erases are instant, no CPU stall | 128 KB erase 1 to 2 s, CPU stalls | IWDG kicked before each erase; HIL-05 measures |
| Analog: VREFINT, BOR | absent | real | `tools/renode/adc_stub.py`; HIL-15 |
| Power loss | a machine reset, flash keeps its contents, no torn writes | real decay, torn programs | FI-01 models torn writes on the host; FI-04 on the board |
| Crypto timing | DWT counts from executed instructions | real cycles with wait states | HIL-04 |

## Found while building

| Date | Difference | How it was found | Resolution |
|---|---|---|---|
|  | System memory (0x1FFF0000) is plain memory in the stock platform, so the flash size register at 0x1FFF7A22 read 0 and the HW_ID check refused every image | EM-01: the PROVISION record showed both slots refused | `sysmem.py` replaces `rom1` and returns 1024 KB, a UID and VREFINT_CAL |
|  | Renode's flash starts as all zeros, not 0xFF | flash-controller trace: the first boot erased S2 | none needed: the store treats a non-blank sector as garbage and erases it before use; a useful robustness check that silicon from the factory does not give |
|  | The STM32F4 flash controller keeps STRT set after an erase, so the next CR write (setting LOCK) logs "Tried to erase flash, but MER and SER are reset" | flash-controller access log | harmless warning; the erase itself completes on the STRT write |
|  | Repo 1's `macro reset` (boot alias and reset flags), defined in a nested include, did not register for the machine; a firmware reset restarted at address 0 | reset loop with PC = 0 | `tools/renode/reset_macro.resc` defines it at the top level |
|  | Renode's server socket terminal mangles some binary streams (frames rich in 0xFF vanished; doubling 0xFF made it worse) | EM-07: TransferData of 400 bytes of header padding never arrived, not even as a COBS discard | the UART link is driven through `CreateUartPtyTerminal` (raw pty), as spec section 8a suggests |
|  | Through Renode's UART pty, frames longer than about 500 bytes never reached the firmware (410 bytes arrived, 610 did not, paced or not; no COBS discard was counted). The firmware link handles 1,031-byte frames in the host test (test_uart_link) and its receive ring is 2 KB | EM-07 bisection with tsn-tester | suspected in the emulator's UART path, not confirmed; EM-07 uses 256-byte TransferData blocks (the contract's 1,024 is a maximum); HIL-06 runs 1,024-byte blocks on the board and settles it |
|  | Frames from the host's vcan interface reach the emulated bxCAN through the SocketCAN bridge in bursts, with no emulated time between them, so the three-frame receive FIFO overflows on a long ISO-TP transfer: with the node's flow control (BS 0, STmin 0) a 200-byte TransferData lost consecutive frames and the node timed out; 64 bytes (9 consecutive frames) worked. A 1 ms host gap was not enough, 5 ms carried 1,024-byte blocks, 10 ms carried everything tried | EM-08 bisection with a raw CAN sniffer on the vcan interface (`candump`-style, in Python) | host side only: tsn-tester paces its consecutive frames with can-isotp's `frame_txtime` at 10 ms in the Renode suites (`test/renode/TsnTester.py`, `CAN_GAP_US`): 5 ms was the smallest gap that carried 1,024-byte blocks, and the suites take 10 ms, the gap that carried everything tried, because they share a loaded machine and Renode's timing varies with load; the node's flow control is unchanged; HIL-07 runs STmin 0 against the board |
|  | Renode's STM32F4 flash controller erases only 16 KB for sector 4 (64 KB on silicon) and 64 KB for sector 5 (128 KB); sectors 6 to 11 are right | EM-15: repo 3's 65 KB image was the first to cross into the upper half of sector 5, and install verification answered TAIL (0x13) because that half still read 0x00; a console probe of every sector pinned the sizes | model fixed, not firmware: `tools/renode/flash_erase_fix.py`, a hook on FLASH_CR installed by every suite's node setup, erases the rest of the sector |
|  | Renode enforces no option bytes: RDP, WRP and the OPTKEYR wrong-sequence lock are not modelled (the stock controller does refuse writes to a locked OPTCR) | EM-14 design | `tools/renode/optbytes.py` models them on the flash controller's register hooks; a machine reset is signalled through `sys.tsn_resets` from the reset macro |
|  | The flash controller allows one hook per register offset; adding a second at the same offset is an error | EM-14 after the erase-size fix | EM-14 replaces the common hook with one that applies both models |
|  | A second test in the same suite run, which creates a new machine, CAN hub and SocketCAN bridge on the same vcan interface after `Reset Emulation`, ended with the Renode process gone ("Connection refused" in teardown) | EM-08 with two test cases | not diagnosed (Renode's own log is hidden under renode-test); EM-08 keeps all CAN checks in one test case, so each suite run creates one bridge. The same crash came back across suites: renode-test shares one Renode process between the suites it is given, so EM-15 after EM-08 in one invocation died the same way (release check). scripts/renode-test.sh and scripts/release-check.sh now run each suite in its own invocation |
|  | With CAN2 present (it shares CAN1's filter banks), the debug log shows every received frame as "Message received" followed by "Message dropped by filter" | can1 debug log during EM-08 | not investigated further: CAN1 does receive the frames (the transfers succeed), so the line is presumed to come from the CAN2 instance, which logs under the master's name |
|  | Under load the emulator answers slower than 1 s of wall time; the tester retried and paired responses with the wrong requests | EM-07 | tsn-tester matches TransferData answers by block counter and drops stale ones; the Renode suites allow 5 s |

## Board-layer hooks
None in product code. The two lean HAL choices (interrupt UART ring, flash busy-wait from flash) are
size decisions (ADR-13), not emulator workarounds, and run the same on both.
