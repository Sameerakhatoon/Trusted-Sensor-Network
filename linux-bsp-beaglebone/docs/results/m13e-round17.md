# M13e round 17: the whole system in emulation

`GW_SYSTEM_NODES=1,2 pytest -m slow -vv -rA test/system`: **5 passed in
452.74 s**, one gateway boot, run 19:43 to 19:51 UTC.

| Part | Version |
|---|---|
| gateway | QEMU `qemu_arm_gateway` image `0.9.0` (B1's updater fixes; the exec bits of; the interface names of) |
| nodes | repo 3 `rtos-internals` at `v0.3.0`, its `tools/renode/node_vcan.py` launcher, on host `vcan0` |
| bootloader | repo 2 `secure-bootloader` at `v0.2.3`, inside repo 3's node images |

| Scenario | Result |
|---|---|
| 01 telemetry from nodes 1 and 2 | PASSED |
| 02 tampered image refused by the gateway | PASSED |
| 03 signed update of node 1 (trial, commit reset, confirm) | PASSED |
| 04 rogue-root image refused by the node at RID 0xFF01 | PASSED |
| 05 node reset during a download | PASSED |

gatewayd's own account of the run (`gatewayd.journal`):

```
[  155.352596] node 1 unseen -> online
[  155.792064] node 2 unseen -> online
[  187.441692] node 1 update rejected: image 1 rejected: hash
[  189.177332] node 1 update started
[  224.783822] node 1 trial image asked to be confirmed; reset to commit slot B
[  230.805558] node 1 update success: slot B confirmed
[  235.207922] node 1 update started
[  261.440105] node 1 update failed: node check 0xFF01 failed, status 0x01
[  270.029656] node 1 update started
[  282.018674] node 1 update failed: no response in TRANSFER (1 sends without flow control from the node, ECOMM)
[  298.364731] node 1 update started
[  331.471745] node 1 trial image asked to be confirmed; reset to commit slot A
[  337.493971] node 1 update success: slot A confirmed
```

Scenario 05 took the second branch: the reset during TransferData ended
the update (ECOMM after the node vanished), node 1 came back on its
confirmed slot B with node 2 still online and still sending, and the same
update sent again completed on slot A at counter 3. The full download
after the reset passed, so repo 3's E14 (frames lost into the emulated
bxCAN FIFO over the vcan bridge after a reset) did not show on this run;
the test still reports it as an expected failure when it does.

## What it took to get here

- Rounds 17a to 17c never reached the scenarios: the gateway boot did not
  finish in time with a second QEMU or a kernel build beside it (17b ended
  in emergency mode when the SD partition did not appear within the 20 min
  device timeout). Every QEMU run now takes `/tmp/gw-qemu.lock`, and 17e
  ran on a quiet host (load 2.2): the gateway reached login in about 100 s.
- Every image built from on had `/usr/libexec/gw-health`
  at mode 0644: gw-health failed with 203/EXEC after login and its
  `FailureAction=reboot` rebooted the gateway. Fixed, with a host
  test that every tracked file with a shebang is executable.

Logs: `~/bsp-build/test-logs/round17.out` and `system-round17/` (console,
boot and gatewayd journals, node UARTs and Renode logs).
