<!-- SPDX-License-Identifier: Apache-2.0 -->
# Toolchain versions and how they are pinned

This repository is built and tested with the versions below. They are the set
on the development machine (WSL2 Ubuntu 24.04) and the set that
`.github/workflows/ci.yml` installs on `ubuntu-24.04`. Where a version matters
for a reproducible result it is pinned in a file in the tree; the rest are the
distribution packages Ubuntu 24.04 ships, recorded here so a second machine can
match them.

The command each tool answers to `--version` with is given so the versions can
be checked. `cmake/arm-none-eabi.cmake` and `scripts/format-check.sh` point back
at this file.

## Compilers and build tools

| Tool | Version | How it is pinned | Used for |
|---|---|---|---|
| `arm-none-eabi-gcc` | 13.2.1 20231009 (Arm GNU toolchain `13.2.rel1`, Ubuntu `15:13.2.rel1-2`) | `cmake/arm-none-eabi.cmake` selects `arm-none-eabi-gcc`; `ARM_GCC: "13.2.rel1"` in `ci.yml` records the expected release; CI installs Ubuntu's `gcc-arm-none-eabi` | every firmware preset (fw-dev, fw-prod, fw-hil, fw-em05) |
| `gcc` (host) | 13.3.0 | `CMAKE_C_COMPILER: gcc` in the host presets (`CMakePresets.json`) | host-test, host-asan, host-cov |
| `clang` | 18.1.3 | `CMAKE_C_COMPILER: clang` in the `host-fuzz` preset | the libFuzzer targets (`scripts/fuzz.sh`) |
| CMake | 3.28.3 | `cmake_minimum_required(VERSION 3.25)` in `CMakeLists.txt`, `cmakeMinimumRequired` 3.25 in `CMakePresets.json` | configure and build |
| Ninja | 1.11.1 | `"generator": "Ninja"` in every preset | build |
| Python | 3.12.3 | `requires-python = ">=3.11"` in `tools/tsnsign/pyproject.toml` | tsnsign, the tests and the CI checks |

The firmware is built `-mcpu=cortex-m4 -mthumb -mfloat-abi=soft` at `-Os`
(MinSizeRel); the soft float ABI keeps `CONTROL.FPCA` at 0 across the handoff
(spec s6.4.3). See `cmake/arm-none-eabi.cmake`.

The Arm GCC release is not hard-pinned by the build: CI installs whatever
`gcc-arm-none-eabi` Ubuntu 24.04 currently packages, which is `13.2.rel1`.
Moving to a different Arm GCC release changes the size of the production
bootloader against the 30,720-byte gate (CI-04), so it is a deliberate step,
not an incidental upgrade. The reproducible-build check (CI-08,
`scripts/ci-repro.sh`) guards against the build directory leaking into the
image, not against a compiler change.

## Static analysis and formatting

| Tool | Version | How it is pinned | Used for |
|---|---|---|---|
| clang-format | 18.1.3 | `scripts/format-check.sh` runs `clang-format-18` by name and refuses any other major version; `ci.yml` installs `clang-format-18`; the style is `.clang-format` | CI-01 format gate |
| cppcheck | 2.13.0 | `scripts/static.sh`, with the MISRA C 2012 addon | CI-05 |
| clang-tidy | 18.1.3 | `scripts/static.sh` | CI-05 |
| gcovr | 7.0 | `scripts/coverage.sh` | CI-03 coverage gate |

clang-format is version-sensitive: formatting the same tree with a different
major version produces a different result, so the check is pinned. The shared
`~/embedded/.venv` carries a newer clang-format that shadows the system
`clang-format` on `PATH` when it is activated; `format-check.sh` never calls a
bare `clang-format`, and the version can be overridden for a local run with
`CLANG_FORMAT=/path/to/clang-format-18`. Vendored code under `third_party/`
is excluded from formatting by `third_party/.clang-format` (`DisableFormat`).

## Emulator and board tools

| Tool | Version | How it is pinned | Used for |
|---|---|---|---|
| Renode | 1.17.0 | `ci.yml` installs `renode_1.17.0_amd64.deb`; linked from `/usr/local/bin/renode` | the Robot suites (`scripts/renode-test.sh`) |
| `renode-test` | ships with Renode 1.17.0 | as above | runs the Robot suites |
| OpenOCD | 0.12.0 | `test/hil/conftest.py` | flashing and the hardware tests (bench only) |
| `gdb-multiarch` | 15.1 | `test/hil` (FI-03 debugger cuts) | the board (bench only) |

Renode 1.17's test runner requires Robot Framework 6.1 (see the Python section).

## Python environment

The repository has its own virtual environment at `.venv`, pinned by
[`requirements.txt`](../requirements.txt) at the repository root. The firmware
build signs every test image with `.venv/bin/python` (`TSN_PYTHON` in
`firmware/CMakeLists.txt`), and `scripts/py-test.sh`, `scripts/renode-test.sh`
and `scripts/release-check.sh` all use it. The README quick start and the CI
jobs install from the same file:

```sh
python3 -m venv .venv && .venv/bin/pip install -r requirements.txt
```

The version that matters most is Robot Framework 6.1: Renode 1.17's
`renode-test` is built against it, and the newer Robot Framework in the shared
`~/embedded/.venv` is not the tested combination. The CAN and UDS packages
(python-can, can-isotp, udsoncan, pyserial) are needed by the tester and the
EM-08 and EM-15 Renode suites, and PyKCS11 by the PKCS#11 signing test
(TOOL-04), which also needs the system packages `softhsm2` and `opensc`. The
exact versions are in `requirements.txt`.

## Sibling repository (repo 1)

The firmware links startup code, the register layer, the clock tree and the
flash, UART and GPIO drivers from repo 1, `stm32-bare-metal`. It is consumed
through CMake `FetchContent` at a pinned commit, set in `firmware/CMakeLists.txt`:

- `TSN_BM_COMMIT = v0.9.3` (tag `v0.9.3`).
- `TSN_BM_GIT` defaults to `file://$HOME/embedded/stm32-bare-metal`, the sibling
  checkout on the development machine. It can be overridden by the `TSN_BM_GIT`
  environment variable (CI sets it to a workspace checkout) or by
  `-DTSN_BM_GIT=...` at configure time; the pinned commit does not change.

Repo 1 has later tags (`v0.9.4` and on); this repository stays on `v0.9.3`
until the pin is moved deliberately, because each move has changed the
bootloader's size against the CI-04 gate.

## Vendored third-party code

These are vendored in `third_party/`, not fetched, and pinned by being checked
in. `tools/ci/check_vendor.py` (CI-12) verifies Monocypher against its recorded
hashes, so it must stay byte for byte upstream.

| Component | Version | Licence |
|---|---|---|
| Monocypher | 4.0.2 | CC0 or BSD-2-Clause |
| Unity | 2.6.0 | MIT |
| fff | 1.1 | MIT |
