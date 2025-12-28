# Comparison with MCUboot (M10, HIL-20)

Status: **not built**. The comparison needs MCUboot's sources and a toolchain to build them for the
STM32F407 (Zephyr with west and its SDK, or a bare-metal port of `bootutil` with Mbed TLS). Neither is
on the shared build machine; installing them is pending a decision by the coordinating session.

## Method, fixed before any number exists

| Setting | This bootloader | MCUboot build |
|---|---|---|
| Board | STM32F407 Discovery | same |
| Signature | Ed25519 (Monocypher 4.0.2) | `BOOT_SIGNATURE_TYPE_ED25519` |
| Hash | SHA-256 | SHA-256 |
| Upgrade strategy | direct XIP A/B with trial and revert | `MCUBOOT_DIRECT_XIP` with `MCUBOOT_DIRECT_XIP_REVERT` |
| Anti-rollback | security counter, OTP in production | `MCUBOOT_HW_ROLLBACK_PROT` where the port allows |
| Optimisation | `-Os` | `-Os` |
| Recovery | UDS over CAN and UART | serial recovery (SMP) over UART |

Measurements, for both: bootloader flash and RAM; reset to the application's first instruction with a
valid image (as LA-01); time to verify a 64 KB image; update time for the same image over UART at
115,200 baud; behaviour under a power cut at every flash operation of an update (as FI-02).

## Results

None yet. This bootloader's own figures are in `docs/perf.md`.
