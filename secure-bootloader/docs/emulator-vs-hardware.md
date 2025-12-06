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
|  | Under load the emulator answers slower than 1 s of wall time; the tester retried and paired responses with the wrong requests | EM-07 | tsn-tester matches TransferData answers by block counter and drops stale ones; the Renode suites allow 5 s |

## Board-layer hooks
None in product code. The two lean HAL choices (interrupt UART ring, flash busy-wait from flash) are
size decisions (ADR-13), not emulator workarounds, and run the same on both.
