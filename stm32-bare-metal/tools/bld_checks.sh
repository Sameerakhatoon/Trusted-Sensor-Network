#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Build-time checks (spec section 7.7) on the fw-debug and fw-release builds:
#   BLD-MAP-01, BLD-MAP-03, BLD-VEC-01  tools/check_elf.py on every image
#   BLD-REL-01                          no test-only handlers in the release ELF
#   BLD-SIZE-02                         bl_subset linked into 20 KB at -Os
#   BLD-MAP-02                          a linker script that puts .dma_bss in
#                                       CCM must fail to link
#   BLD-SVD-01                          tools/svdcheck.py
#   BLD-WARN-01                         the builds use -Werror, so a warning
#                                       already failed them
set -euo pipefail
cd "$(dirname "$0")/.."
PY=${PYTHON:-python3}
fail=0

for img in build/fw-debug/apps/*.elf; do
    "$PY" tools/check_elf.py "$img" || fail=1
done
for img in build/fw-release/apps/*.elf; do
    "$PY" tools/check_elf.py --release "$img" || fail=1
done

# BLD-SIZE-02: the image only exists if the 20 KB link succeeded.
if [ -f build/fw-release/apps/bl_subset.elf ]; then
    used=$(arm-none-eabi-size -A build/fw-release/apps/bl_subset.elf | awk '/^\.(isr_vector|note|text|rodata|ARM|ramfunc|data|ccm_data)/ {s += $2} END {print s}')
    echo "BLD-SIZE-02: bootloader subset uses $used bytes of the 20480-byte budget"
    [ "$used" -le 20480 ] || fail=1
else
    echo "BLD-SIZE-02: bl_subset.elf missing (did the 20 KB link fail?)"
    fail=1
fi

# BLD-MAP-02: move .dma_bss into CCM; the linker ASSERT must reject it.
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed -e 's/} >SRAM1 :bss$/} >SRAM1 :bss/' -e '/^  \.dma_bss (NOLOAD) :/,/>SRAM1 :bss/ s/>SRAM1 :bss/>CCM :ccmbss/' \
    build/fw-release/apps/test_agent.ld > "$tmp/broken.ld"
cat > "$tmp/t.c" <<'EOF'
unsigned char buf[16] __attribute__((section(".dma_bss")));
void Reset_Handler(void) { buf[0] = 1; for (;;) {} }
EOF
if arm-none-eabi-gcc -mcpu=cortex-m4 -mthumb -nostdlib -Wl,--build-id=sha1 -T "$tmp/broken.ld" "$tmp/t.c" \
        -o "$tmp/t.elf" 2> "$tmp/err.txt"; then
    echo "BLD-MAP-02: FAIL, a .dma_bss in CCM linked"
    fail=1
elif grep -q ".dma_bss must lie in SRAM1" "$tmp/err.txt"; then
    echo "BLD-MAP-02: ok, the linker refused .dma_bss in CCM"
else
    echo "BLD-MAP-02: FAIL, link failed for another reason:"
    cat "$tmp/err.txt"
    fail=1
fi

"$PY" tools/svdcheck.py || fail=1
exit $fail
