# M13e: the whole system in emulation

First complete pass of `test/system` with two nodes (round 12 of the day).

## Setup

| Part | What ran |
|---|---|
| Gateway | QEMU `virt` image from `qemu_arm_gateway_defconfig`: U-Boot 2026.10, signed FIT, Linux 7.3.4, gatewayd |
| Nodes | repo 3 (rtos-internals sources) application behind repo 2's dev bootloader (v0.2.0), nodes 1 and 2, each in its own Renode process (repo 3's `tools/renode/node_vcan.py` and later) |
| Bus | host `vcan0`; QEMU `can-host-socketcan`, Renode SocketCAN bridges |
| Test-only changes on the gateway's SD copy | repo 2's dev roots 0 and 1 plus a rogue root 2 in `/etc/gatewayd/node-keys`; images in `/data/m13`; `confirm_timeout_s = 1200`; `uds_p2_min_ms = 2000` |
| Emulator-only settings in the QEMU image | `DefaultDeviceTimeoutSec=20min`, `DefaultTimeoutStartSec=10min`, gatewayd `WatchdogSec=180` (the board keeps 20) |

Command: `GW_SYSTEM_NODES=1,2 pytest -vv -rA test/system`

```
PASSED test/system/test_m13e_whole_system.py::test_m13e_01_telemetry_from_the_nodes
PASSED test/system/test_m13e_whole_system.py::test_m13e_02_tampered_image_refused_by_the_gateway
PASSED test/system/test_m13e_whole_system.py::test_m13e_03_signed_update_of_node_1
PASSED test/system/test_m13e_whole_system.py::test_m13e_04_rogue_signature_refused_by_the_node
PASSED test/system/test_m13e_whole_system.py::test_m13e_05_node_reset_during_download
======================== 5 passed in 837.51s (0:13:57) =========================
```

## Gateway journal (gatewayd lines, telemetry omitted)

```
[  418.888924] gateway gatewayd[207]: node 1 unseen -> online
[  419.919034] gateway gatewayd[207]: node 2 unseen -> online
[  465.090959] gateway gatewayd[207]: node 1 update rejected: image 1 rejected: hash
[  469.633261] gateway gatewayd[207]: node 1 update started
[  527.897447] gateway gatewayd[207]: node 1 lost the programming session in TRANSFER; 10 02 and erase again (restart 1 of 2)
[  535.586939] gateway gatewayd[207]: node 1 lost the programming session in ERASE; 10 02 and erase again (restart 2 of 2)
[  591.483961] gateway gatewayd[207]: node 1 trial image asked to be confirmed; reset to commit slot B
[  597.559951] gateway gatewayd[207]: node 1 update success: slot B confirmed
[  601.768570] gateway gatewayd[207]: node 1 update started
[  653.064077] gateway gatewayd[207]: node 1 update failed: node check 0xFF01 failed, status 0x01
[  662.984984] gateway gatewayd[207]: node 1 update started
[  685.612733] gateway gatewayd[207]: node 1 lost the programming session in TRANSFER; 10 02 and erase again (restart 1 of 2)
[  703.273106] gateway gatewayd[207]: node 1 update failed: no response in TRANSFER
[  713.965509] gateway gatewayd[207]: node 1 update started
[  764.749034] gateway gatewayd[207]: node 1 trial image asked to be confirmed; reset to commit slot A
[  770.790799] gateway gatewayd[207]: node 1 update success: slot A confirmed
```

Read with the scenarios: 465 is scenario 02 (tampered, refused before any
traffic); 469 to 597 scenario 03; 601 to 653 scenario 04 (rogue root, refused
by the node's own check); 662 to 770 scenario 05 (the launcher resets node 1
during the transfer at about 690, the update fails, node 1 comes back on its
confirmed slot B, and the same update sent again commits slot A at
counter 3).

## Observations

- In scenario 03, node 1 left its programming session twice without a reset
  (its log shows two `DOWNLOAD_START` events in one boot). The gateway
  restarted at the erase both times (`UPD_MAX_RESTARTS` is 2) and the update
  completed. Most likely the node's session timer under emulation; reported
  to repo 3. A third loss in one update would have failed it.
- The run before this one (round 11) found the gateway killed by systemd's
  20 s watchdog with two nodes, while the whole guest was starved
  (`systemd-tmpfiles-clean` 17 s CPU); the same daemon and nodes on the host
  never had a loop iteration over 25 ms. Hence the QEMU-only `WatchdogSec`.

## Logs

`~/bsp-build/test-logs/system/` on the build machine: `gateway.console.log`,
`gatewayd.journal`, `gatewayd.unit.log`, `boot.journal`, and per node
`nodes/node<N>.uart` (decode with repo 3's `tools/logdec`) and
`nodes/renode<N>.log`.
