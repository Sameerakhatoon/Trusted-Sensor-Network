# Section 8a audit: Me verified, Mh written and pending hardware

This is a milestone-by-milestone audit against the spec's section 8a (the
emulator-first track). For each milestone it records three things:

- **Code**: the product code for both the Me and the Mh parts is written now.
- **Me**: the part that can be verified now, on the host, in the U-Boot
  sandbox, in QEMU or against Renode, and whether it passes.
- **Mh**: the part that needs the board, written now with its procedure and
  pass criteria, and skipped by CI with the reason "pending hardware".

The Mh tests live in `test/hil/` and are skipped by `test/conftest.py` unless
`GW_HIL=1` is set with a labgrid bench environment; the skip reason is
"pending hardware". T-HIL-01 to T-HIL-43, T-FI-01 to T-FI-10 and T-LA-01 to
T-LA-05 are present there. No result in this file is claimed for the board.

Stage 1 (tag v0.9.0) verified M0 to M9, M12 and the M13 code in emulation.
Stage 2 (tag v0.9.1) adds the runs that were written but not yet run: the
RT smoke bench, the KASAN and lockdep runs, labgrid on QEMU, the clean
rebuild with the CVE rerun, M13e round 17, and the new M15 OTA milestone.
The 24 h emulated soak was not run (not needed for this tag). Every result
below is from  unless it says stage 1.

| M | Milestone | Code | Me (now) | Mh (board) |
|---|-----------|------|----------|------------|
| M0 | Bench and stock boot | complete | T-QEMU-01: `qemu_arm_gateway` boots the signed FIT to gatewayd ready. Pass (stage 1) | stock boot, serial console, bench photos, bus resistance. Written, pending hardware |
| M1 | Own Buildroot image | complete | all defconfigs build in CI; T-CI-04; reproducibility. Pass (stage 1) | T-HIL-01 (SD), T-HIL-02, board boot log. Written, pending hardware |
| M2 | Overlays and buses | complete | overlays compile, `dtc` and binding checks; SocketCAN in QEMU through `kvaser_pci` bridged to host `vcan0`. Pass (stage 1) | T-HIL-04, T-HIL-15, T-HIL-16, T-LA-01 to T-LA-03. Written, pending hardware |
| M3 | AS7341 driver v1 | complete | T-QEMU-06 (driver on `i2c-stub`), T-SA-03 to T-SA-05 (checkpatch, binding, static analysis). Pass (stage 1); T-QEMU-06 failed at random under TCG (the test's shell loop was slower than the 100 ms SMUX timeout) and passes again in stage 2 with `as7341_emu.py` | T-HIL-18, T-HIL-19 with real light. Written, pending hardware |
| M4 | AS7341 buffer, events, PM | complete | T-KUNIT-01, T-CI-12, the buffer path on `i2c-stub`. Pass (stage 1) | T-HIL-20 to T-HIL-23, T-HIL-43. Written, pending hardware |
| M5 | gatewayd telemetry | complete | T-HOST-01 to T-HOST-10, T-QEMU-08, T-FI-05 emulated power cut. Host tests and T-QEMU-08 pass under ASan and UBSan (stage 1, and again in stage 2). T-FI-05 is open: its runs found that stored sample times mixed monotonic and wall time (fixed, host tests pass), and no QEMU run has passed on the final image (the last was stopped under an outside 100 % CPU load on the host); the store's integrity check was ok after every cut it reached | T-HIL-28 to T-HIL-30, T-FI-05 with the relay. Written, pending hardware |
| M6 | Node updates | complete | T-HOST-11 to T-HOST-22, T-QEMU-09, T-QEMU-10, T-FI-08, T-FI-09 against Renode nodes. Pass (stage 1); 47 updater host tests after the stage 2 fixes, 11 vcan tests; T-QEMU-09 and T-QEMU-10 pass again in stage 2 | T-HIL-14, T-HIL-31, T-LA-04 with real nodes. Written, pending hardware |
| M7 | Verified boot | complete | T-UB-01 to T-UB-04 (sandbox), T-QEMU-03, T-CI-06, T-CI-13. Pass (stage 1) | T-HIL-05 to T-HIL-08 on the SPL and U-Boot path. Written, pending hardware |
| M8 | A/B updates | complete | T-QEMU-04, T-QEMU-05, T-HOST-30; T-FI-01 to T-FI-04 as emulated power cuts. Backend and version hook pass (stage 1). Stage 2: T-FI-01 passes (10 cuts in a 202 s install, A after 8, B on trial after 2) and T-FI-04 passes (10 cuts around mark-good, 9 marked, 1 pending, each completed by the next boot); T-FI-02 and T-FI-03 not rerun | T-HIL-09 to T-HIL-13, T-FI-01 to T-FI-04 with the relay. Written, pending hardware |
| M9 | Status driver | complete | T-HOST-40, T-QEMU-07 (gpio-sim). Pass (stage 1), and pass again in stage 2 with the long-press uevent and GET_STATE checks | T-HIL-24 to T-HIL-27 with the real LED and button. Written, pending hardware |
| M10 | Real-time results | complete | RT defconfig and bench built; `qemu_arm_gateway_rt` boots PREEMPT_RT to userspace; `cyclictest` smoke bench in QEMU (T-RT-SMOKE, `test/qemu/test_rt_smoke.py`). Pass: `7.3.4 #1 SMP PREEMPT_RT`, 13 irq threads, boot `running`, 60 s cyclictest completes (min 22 us, avg 425 us, max 190822 us under TCG: host noise, not a latency result) | T-HIL-32 to T-HIL-35, T-LA-05; `docs/results/latency.md` with real histograms. Written, pending hardware (real latency is board-only) |
| M11 | Debug builds | complete | KASAN, lockdep and an oops from `bugdemo.ko` on `qemu_arm_gateway_debug` (`test/qemu/test_debug_bugdemo.py`); `docs/results/debug-builds.md`. Pass: lockdep AB-BA in `bugdemo_abba`, KASAN slab-out-of-bounds in `bugdemo_oob` and slab-use-after-free in `bugdemo_uaf`, the oops in `bugdemo_oops`, and no report in the clean boot; outline KASAN so ftrace patches the kernel; the oops decodes to function and offset only (no DWARF in the module) | T-HIL-36 to T-HIL-39 on the board. Written, pending hardware |
| M12 | Supply chain | complete | CycloneDX SBOM, cve-check triage, legal-info; the 3 affected entries fixed by version overrides. Pass: on the clean BBB rebuild and the QEMU image cve-check reports none of CVE-2026-35189, CVE-2026-13595, CVE-2026-46728, and no shipped entry is new (`docs/results/cve-rerun.md`) | tag `v1.0.0` after the HIL log. Written, pending hardware |
| M13 | MQTT uplink | complete | T-HOST-23, mutual TLS with the private CA on the host; T-QEMU-11 (uplink against a test broker in QEMU). Pass: status and node telemetry received by the broker over mutual TLS | T-HIL-40 to T-HIL-42. Written, pending hardware |
| M14 | labgrid | complete | labgrid driving QEMU with the bench strategy (`test/labgrid/test_labgrid_qemu.py`, `test/hil/labgrid/qemu.yaml`). Pass: boot to shell, and power cut and reboot, 2 of 2 | labgrid with the SD mux and relay on the bench. Written, pending hardware |
| M13e | Whole system in emulation | complete | QEMU gateway plus two Renode nodes behind repo 2's bootloader over host vcan0, signed update trial/confirm/commit. 5 of 5 (round 12), 4 of 5 (round 16). Round 17 on repo 3 v0.3.0: 5 of 5 (`docs/results/m13e-round17.md`), scenario 05 with the reset half and the full download after it | the same on real nodes. Written, pending hardware |
| M15 | OTA delivery (Stage 2 addition) | complete | hawkBit DDI server over mutual TLS, `rauc-hawkbit-updater` in the QEMU gateway, RAUC A/B install and confirm; untrusted bundle refused (T-QEMU-OTA, `test/qemu/test_ota_hawkbit.py`). Host side (DDI, mTLS, PKI reuse) verified. Pass: install into B and mark good after reboot, untrusted bundle refused by RAUC, 2 of 2 | real radio or cellular transport, a transport swap over the same client and bundle. Written, pending hardware |

Before these runs could pass, they found seven product bugs the host tests
could not see; `docs/stage2-open.md` lists them under "Found by the stage 2
runs", each with its fix and test.
