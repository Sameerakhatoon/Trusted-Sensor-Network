# Requirements traceability

The machine-readable form of spec section 7.5, with a status column. Spec
section 7.5 asks CI to check that every requirement ID appears here and in
the spec, and every test ID in a test file; that CI check does not exist
yet.

## Status vocabulary

| Status | Meaning |
|---|---|
| Me passes | the emulator or host part runs and passes |
| written, not yet run | the test exists in the repo but has not run (the QEMU image and the U-Boot sandbox have not finished building) |
| written, pending hardware | the test exists with its procedure and pass criteria and is skipped with "pending hardware" |
| not started | no test or CI job exists yet |

Evidence,: the gatewayd host suite (`ctest` in a build
with `GATEWAYD_SANITIZE=ON`) passed in its last local run; the Python host
tests in `test/host/` show no failures in the local pytest cache; kernel
static checks are as recorded in. There is no CI workflow in
the repo yet, so nothing below has run in CI. Nothing has run on hardware.

Where a requirement has both an Me and an Mh test, the status gives both,
separated by a semicolon.

## Requirement to test

| Requirement | Tests | Status |
|---|---|---|
| BSP-BOOT-01 | T-HIL-01 | written, pending hardware |
| BSP-BOOT-02 | T-CI-04, R-01 | not started (no BeagleBone build yet); R-01 review pending |
| BSP-BOOT-03 | T-CI-04, T-HIL-02 | not started; written, pending hardware |
| BSP-BOOT-04 | T-HIL-02 | written, pending hardware |
| BSP-BOOT-05 | T-HIL-03 | written, pending hardware |
| BSP-BOOT-06 | T-FI-06 | written, pending hardware |
| BSP-BOOT-07 | R-01 | document written (`docs/boot-chain.md`); R-01 review pending |
| BSP-BR-01 | T-CI-04 | not started |
| BSP-BR-02 | T-CI-05 | Me passes |
| BSP-BR-03 | T-CI-04, T-HIL-02 | not started; written, pending hardware |
| BSP-BR-04 | T-CI-05, T-HIL-02 | Me passes; written, pending hardware |
| BSP-BR-05 | T-CI-04 | not started |
| BSP-BR-06 | T-CI-10 | not started |
| BSP-BR-07 | T-SA-06 | not started |
| BSP-BR-08 | T-CI-05, T-QEMU-01 | Me passes (T-CI-05); T-QEMU-01 written, not yet run |
| BSP-DT-01 | T-HIL-04, T-HIL-15 | written, pending hardware |
| BSP-DT-02 | T-HIL-04, T-HIL-18, T-LA-02 | written, pending hardware |
| BSP-DT-03 | T-HIL-24 | written, pending hardware |
| BSP-DT-04 | T-CI-07 | not started |
| BSP-DT-05 | T-CI-08 | not started |
| BSP-DT-06 | T-HIL-07 | written, pending hardware |
| VB-FIT-01 | T-UB-01, T-HIL-05 | written, not yet run; written, pending hardware |
| VB-FIT-02 | T-CI-06, T-CI-13 | Me passes (T-CI-13 and the source `.dtsi` lint); T-CI-06 on the built DTB not started |
| VB-FIT-03 | T-UB-02, T-UB-03, T-QEMU-03, T-HIL-06, T-HIL-07 | written, not yet run; written, pending hardware |
| VB-FIT-04 | T-UB-04, T-CI-13 | Me passes (T-CI-13); T-UB-04 written, not yet run |
| VB-FIT-05 | T-HIL-08 | written, pending hardware |
| VB-FIT-06 | T-SA-06, R-01 | not started; R-01 review pending |
| VB-FIT-07 | T-SA-07 | not started (see `docs/security/cve-triage.md`) |
| VB-FIT-08 | T-CI-04, R-01 | not started (ADR-0011 Proposed) |
| VB-FIT-09 | R-01 | document written (`docs/boot-chain.md`); R-01 review pending |
| OTA-AB-01 | T-QEMU-04, T-HIL-10 | written, not yet run; written, pending hardware |
| OTA-AB-02 | T-HIL-09 | written, pending hardware |
| OTA-AB-03 | T-HOST-30, T-QEMU-04 | Me passes (T-HOST-30); T-QEMU-04 written, not yet run |
| OTA-AB-04 | T-QEMU-05, T-HIL-11 | written, not yet run; written, pending hardware |
| OTA-AB-05 | T-HIL-12 | written, pending hardware |
| OTA-AB-06 | T-HIL-12 | written, pending hardware |
| OTA-AB-07 | T-FI-01, T-FI-02, T-FI-03, T-FI-04 | written, not yet run (QEMU); written, pending hardware (relay) |
| OTA-AB-08 | T-HIL-13 | written, pending hardware (host `test_check_version.py` passes) |
| OTA-AB-09 | T-HIL-09 | written, pending hardware |
| OTA-AB-10 | T-HIL-09, T-HIL-40 | written, pending hardware |
| IIO-AS-01 | T-QEMU-06, T-HIL-18 | written, not yet run; written, pending hardware |
| IIO-AS-02 | T-QEMU-06, R-02 | written, not yet run; R-02 not started |
| IIO-AS-03 | T-QEMU-06, T-HIL-18 | written, not yet run; written, pending hardware |
| IIO-AS-04 | T-KUNIT-01, T-HIL-19 | written, not yet run; written, pending hardware |
| IIO-AS-05 | T-QEMU-06, T-HIL-19 | written, not yet run; written, pending hardware |
| IIO-AS-06 | T-HIL-19 | written, pending hardware |
| IIO-AS-07 | T-HIL-20, T-HIL-21 | written, pending hardware |
| IIO-AS-08 | T-HIL-22 | written, pending hardware |
| IIO-AS-09 | T-HIL-20, T-HIL-23 | written, pending hardware |
| IIO-AS-10 | T-HIL-43 | written, pending hardware |
| IIO-AS-11 | T-SA-04 | binding written, `dt_binding_check` not yet run |
| IIO-AS-12 | T-SA-03, T-SA-05, T-CI-12 | Me passes (checkpatch, `W=1`, kernel-doc, series regenerates); sparse not run |
| IIO-AS-13 | T-SA-05 | Me passes for `W=1` and kernel-doc; sparse not run |
| IIO-AS-14 | T-HIL-20 | written, pending hardware |
| IIO-AS-15 | T-HIL-23 | written, pending hardware |
| KUI-ST-01 | T-QEMU-07, T-HIL-24 | Me passes (T-QEMU-07, stage 1); written, pending hardware |
| KUI-ST-02 | T-HIL-24 | written, pending hardware |
| KUI-ST-03 | T-HIL-25 | written, pending hardware |
| KUI-ST-04 | T-QEMU-07 | Me passes (stage 1) |
| KUI-ST-05 | T-QEMU-07 | Me passes (stage 1) |
| KUI-ST-06 | T-HOST-40, T-QEMU-07 | Me passes (T-HOST-40, and T-QEMU-07 in stage 1; its GET_STATE checks, added in stage 2, not yet rerun) |
| KUI-ST-07 | T-QEMU-07 | Me passes (stage 1) |
| KUI-ST-08 | T-QEMU-07, T-HIL-26 | uevent check added to T-QEMU-07 in stage 2, not yet run; written, pending hardware |
| KUI-ST-09 | T-QEMU-07 | Me passes (stage 1) |
| KUI-ST-10 | T-SA-03, T-HIL-27 | checkpatch on gw-status not recorded; written, pending hardware |
| CAN-LNK-01 | T-HIL-15 | written, pending hardware |
| CAN-LNK-02 | T-HIL-15 | written, pending hardware |
| CAN-LNK-03 | T-HIL-16 | written, pending hardware |
| CAN-LNK-04 | T-HIL-17 | written, pending hardware |
| CAN-LNK-05 | T-FI-07 | written, pending hardware |
| CAN-LNK-06 | T-HOST-05, T-FI-07 | Me passes; written, pending hardware |
| CAN-LNK-07 | T-LA-01, T-LA-03 | capture plan written, pending hardware |
| GW-SYS-01 | T-QEMU-08, T-HIL-28 | written, not yet run; written, pending hardware |
| GW-SYS-02 | T-HIL-30 | written, pending hardware |
| GW-SYS-03 | T-HOST-08, T-HIL-28, T-FI-10 | Me passes (T-HOST-08); T-FI-10 not started; T-HIL-28 pending hardware |
| GW-SYS-04 | T-HOST-07 | Me passes |
| GW-SYS-05 | T-QEMU-08 | written, not yet run |
| GW-TEL-01 | T-HOST-01, T-HOST-02 | Me passes |
| GW-TEL-02 | T-HOST-03 | Me passes |
| GW-TEL-03 | T-HOST-04 | Me passes |
| GW-TEL-04 | T-HOST-05 | Me passes |
| GW-TEL-05 | T-HOST-06, T-FI-05 | Me passes (T-HOST-06); T-FI-05 written, not yet run (QEMU) and pending hardware (relay) |
| GW-TEL-06 | T-HOST-06 | Me passes |
| GW-TEL-07 | T-HIL-29 | written, pending hardware |
| GW-IMG-01 | T-HOST-18 | Me passes |
| GW-IMG-02 | T-HOST-19, T-HOST-20 | Me passes |
| GW-IMG-03 | T-HOST-21 | Me passes |
| GW-IMG-04 | T-HOST-21 | Me passes |
| GW-IMG-05 | T-HOST-22, T-HIL-14 | Me passes; written, pending hardware |
| GW-IMG-06 | T-QEMU-09 | written, not yet run |
| GW-UDS-01 | T-QEMU-09 | written, not yet run |
| GW-UDS-02 | T-HOST-11, T-QEMU-09, T-HIL-14 | Me passes (T-HOST-11); T-QEMU-09 written, not yet run; T-HIL-14 pending hardware |
| GW-UDS-03 | T-HOST-12 | Me passes |
| GW-UDS-04 | T-HOST-13 | Me passes |
| GW-UDS-05 | T-HOST-14 | Me passes |
| GW-UDS-06 | T-HOST-15 | Me passes |
| GW-UDS-07 | T-HOST-16, T-QEMU-10 | Me passes (T-HOST-16); T-QEMU-10 written, not yet run |
| GW-UDS-08 | T-HOST-17, T-FI-08 | Me passes; written, pending hardware |
| GW-UDS-09 | T-QEMU-09 | written, not yet run |
| GW-UDS-10 | T-HIL-14, T-FI-09 | written, pending hardware |
| GW-UDS-11 | T-HIL-31, T-LA-04 | written, pending hardware |
| GW-UDS-12 | T-QEMU-09 | written, not yet run |
| RT-LAT-01 | T-HIL-33 | written, pending hardware (all three kernels have defconfigs; the `CONFIG_PREEMPT` image is not built yet) |
| RT-LAT-02 | T-HIL-33, T-HIL-34 | written, pending hardware |
| RT-LAT-03 | T-HIL-33 | written, pending hardware |
| RT-LAT-04 | T-HIL-33 | written, pending hardware |
| RT-LAT-05 | T-HIL-33, T-HIL-34 | written, pending hardware |
| RT-LAT-06 | T-HIL-35 | written, pending hardware |
| RT-LAT-07 | T-LA-05 | capture plan written; deferred to stage 3: the P8.14 trace pin is muxed and reserved, nothing drives it yet |
| DBG-K-01 | T-HIL-36 | written, pending hardware |
| DBG-K-02 | T-HIL-36 | written, pending hardware |
| DBG-K-03 | T-HIL-37 | written, pending hardware (QEMU captures planned) |
| DBG-K-04 | T-HIL-23, T-HIL-27 | written, pending hardware |
| DBG-K-05 | T-HIL-38 | written, pending hardware |
| DBG-K-06 | T-HIL-39 | written, pending hardware |
| UP-MQ-01 | T-QEMU-11, T-HIL-40 | not started (T-QEMU-11); written, pending hardware |
| UP-MQ-02 | T-QEMU-11 | not started |
| UP-MQ-03 | T-HIL-40 | written, pending hardware |
| UP-MQ-04 | T-HIL-41 | written, pending hardware |
| UP-MQ-05 | T-HIL-42 | written, pending hardware |
| UP-MQ-06 | T-HOST-23, T-HIL-40 | Me passes; written, pending hardware |
| UP-MQ-07 | T-HOST-23, T-FI-10 | Me passes (T-HOST-23); T-FI-10 not started |
| SC-SB-01 | T-CI-09 | not started |
| SC-SB-02 | T-CI-09 | not started |
| SC-SB-03 | T-CI-09, R-03 | not started |
| SC-SB-04 | T-CI-11 | not started |
| SC-SB-05 | T-CI-11 | not started |

## Test status

| Tests | Where | Status |
|---|---|---|
| T-HOST-01 to T-HOST-08 | `gatewayd/tests/test_decode.c`, `test_telemetry.c`, `test_core.c` | Me passes |
| T-HOST-09 | the host suite built with ASan and UBSan | Me passes |
| T-HOST-10 | libFuzzer targets (`GATEWAYD_FUZZ` option exists, no targets) | not started |
| T-HOST-11 to T-HOST-17, T-HOST-22 | `gatewayd/tests/test_updater.c` | Me passes |
| T-HOST-18 to T-HOST-21 | `gatewayd/tests/test_imgverify.c` | Me passes |
| T-HOST-23 | `gatewayd/tests/test_core.c` | Me passes |
| T-HOST-30 | `test/host/test_rauc_backend.py` | Me passes |
| T-HOST-31 (repo-local ID) | `test/host/test_config_lint.py`: `fw_env.config` against the U-Boot offsets | Me passes |
| T-HOST-40 | `test/host/test_gw_status_uapi.py` | Me passes (C11, C++17; the ARM compile skips without a cross compiler) |
| T-KUNIT-01 | `kernel/drivers/as7341/as7341_kunit.c`, `kernel/kunit/as7341.kunitconfig` | written, not yet run |
| T-UB-01 to T-UB-04 | `test/uboot-sandbox/test_vboot.py` | written, not yet run |
| T-QEMU-01 to T-QEMU-10 | `test/qemu/`, `test/guest/` | written, not yet run |
| T-QEMU-11 | none | not started |
| T-HIL-01 to T-HIL-43 | `test/hil/` | written, pending hardware |
| T-LA-01 to T-LA-05 | `test/captures/README.md` (capture plans) | written, pending hardware |
| T-FI-01 to T-FI-05 | `test/qemu/test_ab_update.py` (QEMU) and `test/hil/test_updates_and_power.py` | written, not yet run (QEMU); written, pending hardware |
| T-FI-06 to T-FI-09 | `test/hil/` | written, pending hardware |
| T-FI-10 | none | not started |
| T-SA-01, T-SA-02 | no `.clang-format`, `.clang-tidy` or cppcheck setup | not started |
| T-SA-03 | AS7341 series | Me passes (recorded in); gw-status not recorded |
| T-SA-04 | `dt_binding_check` | not yet run |
| T-SA-05 | `W=1` and kernel-doc | Me passes for the AS7341 series; sparse not run (Ubuntu's 0.6.4 too old for 7.3) |
| T-SA-06, T-SA-07, T-SA-08 | secret scan, CVE triage, shellcheck | not started |
| T-CI-05, T-CI-13 | `test/host/test_config_lint.py` | Me passes (locally; no CI job) |
| T-CI-12 | `tools/kernel-series.sh --check` | Me passes (locally; no CI job) |
| T-CI-01 to T-CI-04, T-CI-06 to T-CI-11 | CI pipeline | not started |
| R-01 | `docs/boot-chain.md`, `docs/threat-model.md` | written, review pending |
| R-02, R-03 | AS7341 series review, CVE triage review | not started |

Infrastructure tests that trace to spec section 9 rather than to a
requirement: T-CI-01, T-CI-02, T-CI-03, T-SA-01, T-SA-02, T-SA-08,
T-HOST-09, T-HOST-10, T-QEMU-02 and T-HIL-32.
