#!/usr/bin/env bash
# repo2_boot.sh: build repo 2's dev bootloader and golden image from the
# pinned submodule into build/repo2-fw-dev, for T-RENODE-03 (repo 2's
# docs/renode-bringup.md, option A). The submodule's tree is not written:
# the build directory is ours.
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
sb=$root/third_party/secure-bootloader
py=${TSN_PYTHON:-$HOME/embedded/.venv/bin/python}
cmake -S "$sb" -B "$root/build/repo2-fw-dev" -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE="$sb/cmake/arm-none-eabi.cmake" -DCMAKE_BUILD_TYPE=MinSizeRel \
      -DTSN_PROFILE=dev -DTSN_PYTHON="$py" >/tmp/ri-r2cfg.log 2>&1 || { tail -30 /tmp/ri-r2cfg.log; exit 1; }
cmake --build "$root/build/repo2-fw-dev" -j 6 --target bootloader golden_signed 2>&1 | tail -3
