# Third-party code

This list doubles as a minimal software bill of materials. Each entry is a git
submodule pinned to a release tag.

| Component | Path | Version | Licence | Used for |
|---|---|---|---|---|
| FreeRTOS-Kernel | `third_party/FreeRTOS-Kernel` | V11.1.0 (LTS line), commit dbf70559 | MIT | product firmware kernel (Part B) |
| Unity | `third_party/unity` | v2.6.0, commit 860062d5 | MIT | host unit tests |
| fff | `third_party/fff` | v1.1, commit 7e09f07e | MIT | fakes in host tests |

Sibling repositories of the trusted sensor network are consumed from their
local paths at pinned commits once they publish them:

| Component | Path | Licence | Used for |
|---|---|---|---|
| stm32-bare-metal (repo 1) | `third_party/stm32-bare-metal` | per repo 1 | drivers, startup, fault capture |
| secure-bootloader (repo 2) | `third_party/secure-bootloader` | per repo 2 | `lib/bootstate`, `lib/image`, flash layout |

The `tk` kernel under `kernel/` is original code written from the ARMv7-M
Architecture Reference Manual, the Cortex-M4 Generic User Guide, Arm AN298 and
the RISC-V privileged specification. It is not derived from FreeRTOS or from
any course scheduler.
