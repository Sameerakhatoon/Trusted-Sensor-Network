#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
#
# RAUC custom bootloader backend for U-Boot's boot counter (ADR-03, OTA-AB-03).
#
# RAUC's own U-Boot scheme uses BOOT_ORDER and BOOT_x_LEFT. This gateway uses
# U-Boot's bootcount/bootlimit/altbootcmd instead, so RAUC's four questions are
# mapped onto three environment variables, the only ones the locked U-Boot
# environment imports (ADR-06):
#
#   slot               A or B: the slot U-Boot boots
#   upgrade_available  1 while the primary slot is on trial
#   bootcount          incremented by U-Boot on each trial boot
#
#   get-primary          print slot
#   set-primary X        record X as the trial slot, then
#                        slot=X upgrade_available=1 bootcount=0, one write
#   get-state X          bad if X is on trial (primary with upgrade_available=1)
#                        or X is the recorded trial slot but no longer primary
#                        (U-Boot's altbootcmd or set-state X bad rolled it back)
#   set-state X good     if X is the booted slot: upgrade_available=0 bootcount=0
#                        and forget X as the trial slot
#   set-state X bad      if X is the primary: slot=<other> upgrade_available=0
#   get-current          rauc.slot= from the kernel command line
#
# The environment alone cannot tell a rolled-back slot from the old slot of
# a successful update (both are slot=<other> upgrade_available=0), and the
# locked environment takes no new variable. So set-primary also records the
# trial slot in TRIAL_FILE on /data (RAUC's data directory), before it
# writes the environment: a power cut between the two leaves a recorded
# slot that is not primary, which reads bad, the safe answer for a slot
# whose install did not finish.
#
# Every change is a single fw_setenv -s, so the redundant environment is
# written once: a power cut leaves either the old or the new copy valid.
# FW_PRINTENV, FW_SETENV, PROC_CMDLINE and TRIAL_FILE can be overridden for
# host tests (T-HOST-30).
set -eu

FW_PRINTENV=${FW_PRINTENV:-fw_printenv}
FW_SETENV=${FW_SETENV:-fw_setenv}
PROC_CMDLINE=${PROC_CMDLINE:-/proc/cmdline}
TRIAL_FILE=${TRIAL_FILE:-/data/rauc/uboot-backend.trial}

getvar() {
	$FW_PRINTENV -n "$1" 2>/dev/null || true
}

setvars() { # "name value" pairs, one per argument
	script=$(mktemp)
	rc=0
	for kv in "$@"; do
		printf '%s\n' "$kv" >>"$script" || rc=$?
	done
	# set -e would exit on a failed fw_setenv before the rm; keep the status
	[ "$rc" -ne 0 ] || $FW_SETENV -s "$script" || rc=$?
	rm -f "$script"
	return $rc
}

trial_slot() {
	cat "$TRIAL_FILE" 2>/dev/null || true
}

set_trial() { # $1: slot name, or empty to forget
	if [ -z "$1" ]; then
		rm -f "$TRIAL_FILE"
		return 0
	fi
	mkdir -p "$(dirname "$TRIAL_FILE")"
	printf '%s\n' "$1" >"$TRIAL_FILE.tmp"
	sync "$TRIAL_FILE.tmp" 2>/dev/null || sync
	mv -f "$TRIAL_FILE.tmp" "$TRIAL_FILE"
}

other() {
	if [ "$1" = A ]; then echo B; else echo A; fi
}

check_name() {
	case "$1" in
	A | B) ;;
	*) echo "uboot-backend: unknown slot '$1'" >&2; exit 2 ;;
	esac
}

current() {
	for w in $(cat "$PROC_CMDLINE"); do
		case "$w" in rauc.slot=*) echo "${w#rauc.slot=}"; return 0 ;; esac
	done
	return 1
}

primary() {
	s=$(getvar slot)
	# U-Boot treats anything but B as A (bootcmd in board/common/uboot-env-common.txt)
	if [ "$s" = B ]; then echo B; else echo A; fi
}

cmd=${1:-}
case "$cmd" in
get-primary)
	primary
	;;
set-primary)
	check_name "${2:-}"
	set_trial "$2"
	setvars "slot $2" "upgrade_available 1" "bootcount 0"
	;;
get-state)
	check_name "${2:-}"
	if [ "$(primary)" = "$2" ]; then
		if [ "$(getvar upgrade_available)" = 1 ]; then
			echo bad
		else
			echo good
		fi
	elif [ "$(trial_slot)" = "$2" ]; then
		echo bad # its trial ended in a rollback
	else
		echo good
	fi
	;;
set-state)
	check_name "${2:-}"
	case "${3:-}" in
	good)
		# only the running slot can prove itself good
		if [ "$(current || true)" = "$2" ]; then
			setvars "upgrade_available 0" "bootcount 0"
			if [ "$(trial_slot)" = "$2" ]; then
				set_trial ""
			fi
		fi
		;;
	bad)
		if [ "$(primary)" = "$2" ]; then
			setvars "slot $(other "$2")" "upgrade_available 0" "bootcount 0"
		fi
		;;
	*)
		echo "uboot-backend: set-state needs good or bad" >&2
		exit 2
		;;
	esac
	;;
get-current)
	current
	;;
*)
	echo "usage: $0 get-primary|set-primary X|get-state X|set-state X good|bad|get-current" >&2
	exit 2
	;;
esac
