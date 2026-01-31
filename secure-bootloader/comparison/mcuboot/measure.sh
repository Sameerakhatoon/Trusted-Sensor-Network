#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# M10 measurements in Renode (SB-CMP-02), after build.sh. Signs the test images
# into build/mcuboot/renode/ and runs comparison/mcuboot/renode/cmp_boot.robot,
# which measures this bootloader and both MCUboot builds the same way.
# Results: build/mcuboot/renode/results.txt and build/mcuboot/*/mcuboot.size.txt.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$HERE/../.." && pwd)"
MB="$REPO/build/mcuboot"
OUT="$MB/renode"
: "${ZEPHYRPROJECT:=$HOME/zephyrproject}"
KEY="$ZEPHYRPROJECT/bootloader/mcuboot/root-ed25519.pem"   # MCUboot's dev key, as sysbuild signs with
IMGTOOL="${IMGTOOL:-$HOME/zephyr-venv/bin/imgtool}"
[ -f "$MB/direct-xip/mcuboot/zephyr/zephyr.elf" ] || { echo "run build.sh first" >&2; exit 2; }
# This bootloader as the dev profile minus the 200 ms boot-catch window (a busy wait, not
# boot work), so both bootloaders are measured from reset to the jump doing only boot work.
FWM="$REPO/build/fw-measure"
# CFLAGS (not -DCMAKE_C_FLAGS, which would replace the toolchain's CPU flags) adds the define.
rm -rf "$FWM"
CFLAGS=-DTSN_BOOT_CATCH_MS=0u cmake -S "$REPO" -B "$FWM" -G Ninja \
	-DCMAKE_TOOLCHAIN_FILE="$REPO/cmake/arm-none-eabi.cmake" -DCMAKE_BUILD_TYPE=MinSizeRel -DTSN_PROFILE=dev >/dev/null
nice -n 10 cmake --build "$FWM" -j 2 > "$MB/fw-measure-build.log" 2>&1 || { tail -20 "$MB/fw-measure-build.log"; exit 1; }
rm -rf "$OUT"; mkdir -p "$OUT"

pad_to() { # file size: pad a copy to size bytes with 0x5A (not 0xFF, which tsnsign trims as erased flash)
	python3 -c "import sys; d=open(sys.argv[1],'rb').read(); n=int(sys.argv[3],0); assert len(d)<=n; open(sys.argv[2],'wb').write(d+b'\x5a'*(n-len(d)))" "$1" "$2" "$3"
}
sign() { # in out version counter extra...
	local in="$1" out="$2" ver="$3" ctr="$4"; shift 4
	"$IMGTOOL" sign --key "$KEY" --header-size 0x200 --align 1 --version "$ver" --security-counter "$ctr" "$@" "$in" "$out"
}

DX="$MB/direct-xip/app/zephyr/zephyr.bin"
SM="$MB/swap-move/app/zephyr/zephyr.bin"
# direct-XIP with revert boots only a confirmed image: --pad --confirm writes the trailer.
sign "$DX" "$OUT/dx_small.bin" 0.0.1 1 --slot-size 0x60000 --pad --confirm
pad_to "$DX" "$OUT/dx_64k_in.bin" $((0x200 + 0x10000))
sign "$OUT/dx_64k_in.bin" "$OUT/dx_64k.bin" 0.0.1 1 --slot-size 0x60000 --pad --confirm
# swap-move: v1 runs from the primary; v2 with a trailer in the secondary is a pending (test) upgrade.
sign "$SM" "$OUT/sm_v1.bin" 0.0.1 1 --slot-size 0x80000
sign "$SM" "$OUT/sm_v2_pending.bin" 0.0.2 2 --slot-size 0x60000 --pad
# This bootloader: the same app_v1_A padded to a 64 KB payload, signed with the dev image key.
# app_v1_A.bin starts at the vector table; tsnsign's raw input carries the blank 512-byte header region.
python3 -c "import sys; d=b'\xff'*0x200+open(sys.argv[1],'rb').read(); open(sys.argv[2],'wb').write(d)" \
	"$FWM/firmware/app_v1_A.bin" "$OUT/tsn_hdr.bin"
pad_to "$OUT/tsn_hdr.bin" "$OUT/tsn_64k_in.bin" $((0x200 + 0x10000))
PYTHONPATH="$REPO/tools/tsnsign" "$REPO/.venv/bin/python" -m tsnsign sign \
	--key "$REPO/keys/dev/dev-image-k1.pem" --cert "$REPO/keys/dev/dev-image-k1.kcrt" \
	--slot A --version 1.0.0 --counter 1 --in "$OUT/tsn_64k_in.bin" --out "$OUT/tsn_64k.tsn" \
	--log "$OUT/signing-log.jsonl"
ls -l "$OUT"/*.bin "$OUT"/*.tsn
for f in "$FWM/firmware/app_v1_A.tsn" "$OUT/tsn_64k.tsn"; do
	PYTHONPATH="$REPO/tools/tsnsign" "$REPO/.venv/bin/python" -m tsnsign inspect --in "$f" | grep -i -E 'payload|size' | head -2
done

. "$REPO/.venv/bin/activate"
# Both MCUboot slots erased, as on silicon (0x20000 to the end of flash).
head -c $((0xE0000)) /dev/zero | tr '\000' '\377' > "$OUT/ff_slots.bin"

nice -n 10 renode-test --results-dir "$OUT/robot" "$HERE/renode/cmp_boot.robot"
echo "== results"; cat "$OUT/results.txt"
