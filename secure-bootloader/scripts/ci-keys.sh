#!/bin/bash
# SPDX-License-Identifier: Apache-2.0
# CI-13 (SB-KEY-01): no private key in the repository outside keys/dev/.
# keys/dev/ holds the DEV-INSECURE hierarchy on purpose (keys/README.md): every
# dev certificate carries the DEV flag, which a production bootloader refuses.
# Anything else that looks like a private key, by name or by PEM header, fails:
# committed files and untracked files that .gitignore does not hide.
set -euo pipefail
cd "$(dirname "$0")/.."
fail=0
while IFS= read -r f; do
    [ -f "$f" ] || continue
    case "$f" in keys/dev/*) continue ;; esac
    reason=""
    case "$(basename "$f")" in
        *_priv*|*-priv*|*.priv|*.key|*.pass) reason="name looks like a private key or passphrase" ;;
    esac
    if [ -z "$reason" ] && grep -Eq -- '-----BEGIN ([A-Z0-9]+ )*PRIVATE KEY-----' "$f" 2>/dev/null; then
        reason="contains a PEM private key"
    fi
    if [ -n "$reason" ]; then
        echo "CI-13 FAIL: $f: $reason (only keys/dev/ may hold private keys)"
        fail=1
    fi
done < <(git ls-files; git ls-files --others --exclude-standard)
[ "$fail" -eq 0 ] && echo "CI-13 OK: no private key outside keys/dev/"
exit "$fail"
