#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# Regenerate the kernel patch series from the kernel worktree, and the
# copies Buildroot applies (T-CI-12).
#
#   tools/kernel-series.sh            write kernel/patches/ and br2-external/patches/linux/
#   tools/kernel-series.sh --check    fail if the committed patches differ
#
# The worktree ($KSRC, default ~/bsp-build/linux) has v7.3.4 tagged and two
# branches on it: as7341 (the upstream series) and gateway-dts (local).
# Patches are made with fixed options (no signature, zero commit hash,
# full index) so the output is byte-identical from run to run.
set -eu

top=$(cd "$(dirname "$0")/.." && pwd)
KSRC=${KSRC:-$HOME/bsp-build/linux}
check=0
[ "${1:-}" = "--check" ] && check=1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

fp() { # range outdir [extra args]
	range=$1; out=$2; shift 2
	git -C "$KSRC" format-patch -q --no-signature --zero-commit --full-index \
		--no-numbered-files --subject-prefix=PATCH -o "$out" "$@" "$range" >/dev/null
	# format-patch numbers files from 0001; keep only the patch bodies stable
	sed -i '/^From [0-9a-f]\{40\} /s/^From [0-9a-f]* /From 0000000000000000000000000000000000000000 /' "$out"/*.patch
}

mkdir -p "$work/as7341" "$work/gateway-dts" "$work/br"
fp v7.3.4..as7341 "$work/as7341" --cover-letter --numbered
fp v7.3.4..gateway-dts "$work/gateway-dts"
# the cover letter text is kept in the repo and spliced in
if [ -f "$top/kernel/patches/as7341/cover-letter.txt" ]; then
	python3 - "$work/as7341/0000-cover-letter.patch" "$top/kernel/patches/as7341/cover-letter.txt" <<'EOF'
import sys
p, body = sys.argv[1], open(sys.argv[2]).read()
s = open(p).read()
subj_start = s.index("Subject: [PATCH 0/")
subj_end = s.index("\n", subj_start)
title, text = body.split("\n", 1)
s = s[:subj_start] + "Subject: [PATCH 0/6] " + title + s[subj_end:]
s = s.replace("*** BLURB HERE ***", text.strip())
s = s.replace("*** SUBJECT HERE ***", title)
open(p, "w").write(s)
EOF
	# the cover letter is dated "now"; date it like the last patch instead
	d=$(git -C "$KSRC" log -1 --format=%aD as7341)
	sed -i "s/^Date: .*/Date: $d/" "$work/as7341/0000-cover-letter.patch"
fi
n=1
for f in "$work"/as7341/0*-*.patch; do
	case "$f" in *0000-cover-letter.patch) continue ;; esac
	cp "$f" "$work/br/$(printf '%04d' $n)-$(basename "$f" | cut -d- -f2-)"
	n=$((n + 1))
done
for f in "$work"/gateway-dts/*.patch; do
	cp "$f" "$work/br/0101-$(basename "$f" | cut -d- -f2-)"
done

status=0
sync_dir() { # src dst pattern
	if [ $check -eq 1 ]; then
		for f in "$1"/*.patch; do
			cmp -s "$f" "$2/$(basename "$f")" || { echo "stale: $2/$(basename "$f")" >&2; status=1; }
		done
	else
		mkdir -p "$2"
		rm -f "$2"/*.patch
		cp "$1"/*.patch "$2"/
	fi
}
sync_dir "$work/as7341" "$top/kernel/patches/as7341"
sync_dir "$work/gateway-dts" "$top/kernel/patches/gateway-dts"
sync_dir "$work/br" "$top/br2-external/patches/linux"
[ $check -eq 1 ] || ls "$top/br2-external/patches/linux"
exit $status
