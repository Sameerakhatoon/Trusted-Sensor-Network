#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# RAUC pre-install handler: refuse a downgrade (OTA-AB-08).
#
# A FIT has no anti-rollback, and RAUC's compatible check does not compare
# versions, so an old, validly signed bundle with a known bug could be
# installed. This hook compares the bundle version (RAUC_MF_VERSION) with
# the running system's VERSION_ID and refuses anything lower, unless a
# developer has created /run/gateway-allow-downgrade for this boot only
# (it lives in /run, so it never survives a reboot).
set -eu

OS_RELEASE=${OS_RELEASE:-/usr/lib/os-release}
FLAG=${ALLOW_FLAG:-/run/gateway-allow-downgrade}

# RAUC 1.15 does not pass RAUC_MF_VERSION to system handlers such as
# pre-install (only to bundle hooks), so read the version from the mounted
# bundle's manifest; RAUC_MF_VERSION is used when a caller does provide it.
new=${RAUC_MF_VERSION:-}
manifest=${RAUC_BUNDLE_MOUNT_POINT:-/nonexistent}/manifest.raucm
if [ -z "$new" ] && [ -f "$manifest" ]; then
	new=$(sed -n '/^\[update\]/,/^\[/s/^version=//p' "$manifest" | head -n1)
fi
[ -n "$new" ] || { echo "check-version: bundle has no version" >&2; exit 1; }
cur=$(sed -n 's/^VERSION_ID=//p' "$OS_RELEASE" | tr -d '"')
[ -n "$cur" ] || { echo "check-version: running version unknown" >&2; exit 1; }

# strip git describe decorations for the comparison: 0.3.0-5-gabc -> 0.3.0.5
norm() { echo "$1" | sed -e 's/^v//' -e 's/-dirty$//' -e 's/-g[0-9a-f]*$//' -e 's/-/./g'; }
n=$(norm "$new")
c=$(norm "$cur")
lowest=$(printf '%s\n%s\n' "$n" "$c" | sort -V | head -n1)
if [ "$n" != "$c" ] && [ "$lowest" = "$n" ]; then
	if [ -e "$FLAG" ]; then
		echo "check-version: downgrade $cur -> $new allowed by $FLAG"
		exit 0
	fi
	echo "check-version: refusing downgrade from $cur to $new" >&2
	exit 1
fi
echo "check-version: $cur -> $new"
