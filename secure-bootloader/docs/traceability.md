# Traceability

Requirement to tests, from the specification's section 7.9. HIL, LA and FI-03/FI-04 tests are written and waiting ("pending hardware").

| Requirement | Tests |
|---|---|
| SB-PROT-01 | UT-40, HIL-14, HIL-19 |
| SB-PROT-02 | UT-40, EM-14, HIL-14, HIL-19 |
| SB-PROT-03 | UT-40, HIL-19 |
| SB-PROT-04 | EM-14, HIL-12 |
| SB-PROT-05 | UT-40, EM-11, EM-14, HIL-19 |
| SB-PROT-06 | HIL-15, HIL-19 |
| SB-PROT-07 | HIL-11 |
| SB-BOOT-01 | UT-30, EM-01, HIL-01 |
| SB-BOOT-02 | UT-30 to UT-36 |
| SB-BOOT-03 | UT-31, EM-03 |
| SB-BOOT-04 | UT-32, EM-13, HIL-10, LA-06 |
| SB-BOOT-05 | UT-32, EM-13 |
| SB-BOOT-06 | UT-33, FI-06 |
| SB-BOOT-07 | UT-34, EM-10 |
| SB-BOOT-08 | UT-35, EM-09, HIL-16 |
| SB-BOOT-09 | UT-35, HIL-16 |
| SB-BOOT-10 | UT-31, EM-03 |
| SB-BOOT-11 | UT-36, EM-01 (write counter in DID 0xFD02 stays 0) |
| SB-HO-01 | UT-37 |
| SB-HO-02 | EM-02, HIL-03 |
| SB-HO-03 | EM-02, HIL-03 |
| SB-HO-04 | EM-02, HIL-03 |
| SB-HO-05 | EM-02 |
| SB-HO-06 | EM-13, HIL-10 |
| SB-META-01 | UT-10 |
| SB-META-02 | UT-10, UT-14 |
| SB-META-03 | UT-13 |
| SB-META-04 | UT-31, EM-03 |
| SB-META-05 | UT-11, EM-05 |
| SB-META-06 | UT-11, UT-15 |
| SB-META-07 | UT-12, FI-01, FI-02, FI-03, FI-04, FI-05 |
| SB-META-08 | UT-10 (built once with `TSN_BOOTLOADER` and once without, API surface checked) |
| SB-META-09 | EM-11 |
| SB-CTR-01 | UT-03, UT-04, TOOL-03 |
| SB-CTR-02 | UT-16, EM-06, HIL-09, FI-08 |
| SB-CTR-03 | UT-16 |
| SB-CTR-04 | UT-16, EM-03 |
| SB-CTR-05 | UT-17, UT-18, HIL-17, HIL-19 |
| SB-CTR-06 | UT-19 |
| SB-CTR-07 | UT-17 (dev stub), CI-02 (dev build has no OTP write symbol) |
| SB-IMG-01 | UT-03, TOOL-03 |
| SB-IMG-02 | UT-03, TOOL-03 |
| SB-IMG-03 | UT-04, FZ-01 |
| SB-IMG-04 | UT-04 |
| SB-IMG-05 | UT-07, TOOL-02 |
| SB-IMG-06 | UT-04 |
| SB-IMG-07 | UT-07, EM-04, FI-09 |
| SB-IMG-08 | UT-07 |
| SB-IMG-09 | UT-03 |
| SB-IMG-10 | UT-03 |
| SB-IMG-11 | UT-07, FI-12 |
| SB-CRY-01 | UT-07, EM-01 |
| SB-CRY-02 | UT-05 |
| SB-CRY-03 | UT-06 |
| SB-CRY-04 | UT-07, TOOL-02 |
| SB-CRY-05 | HIL-04, LA-01 |
| SB-CRY-06 | CI-12 review item, UT-07 (no secret inputs to the verifier API) |
| SB-CRY-07 | UT-42, CI-07 |
| SB-KEY-01 | UT-07, CI-02 (symbol check: no private key material in the image), CI-13 (no private key file in the repository outside keys/dev/) |
| SB-KEY-02 | UT-07, FI-07 |
| SB-KEY-03 | UT-07, FI-13 |
| SB-KEY-04 | UT-07 |
| SB-KEY-05 | UT-08 |
| SB-KEY-06 | UT-08 |
| SB-KEY-07 | UT-08 |
| SB-TOOL-01 | TOOL-01, TOOL-05, TOOL-06 |
| SB-TOOL-02 | TOOL-01, TOOL-03 |
| SB-TOOL-03 | TOOL-02 |
| SB-TOOL-04 | TOOL-01 |
| SB-TOOL-05 | TOOL-01, HIL-08 |
| SB-TOOL-06 | TOOL-04 |
| SB-TOOL-07 | TOOL-06 |
| SB-TOOL-08 | TOOL-06, CI-08 |
| SB-UART-01 | HIL-06 |
| SB-UART-02 | UT-01, UT-02, LA-05 |
| SB-UART-03 | UT-01, FZ-02, FI-15 |
| SB-UART-04 | HIL-06 |
| SB-UART-05 | EM-07 |
| SB-ISO-01 | HIL-02, LA-02 |
| SB-ISO-02 | UT-20, EM-08 |
| SB-ISO-03 | UT-20, LA-02 |
| SB-ISO-04 | UT-23, FZ-03 |
| SB-ISO-05 | UT-21, UT-22 |
| SB-ISO-06 | UT-24 |
| SB-ISO-07 | HIL-07, FI-15 |
| SB-ISO-08 | HIL-07 (bus-off by shorting CANH to CANL briefly, counter checked) |
| SB-UDS-01 | UT-26 |
| SB-UDS-02 | UT-26 |
| SB-UDS-03 | UT-26, FZ-04 |
| SB-UDS-04 | UT-28, LA-02 |
| SB-UDS-05 | UT-25 |
| SB-UDS-06 | UT-25 |
| SB-UDS-07 | UT-25 (security build) |
| SB-UDS-08 | UT-26, EM-08 |
| SB-UDS-09 | UT-27, FI-11 |
| SB-UDS-10 | UT-26, HIL-07 |
| SB-UDS-11 | UT-07, EM-08, EM-15 |
| SB-UDS-12 | UT-26, FI-14 |
| SB-UDS-13 | EM-08, HIL-07 |
| SB-UDS-14 | HIL-15 |
| SB-REC-01 | EM-10 |
| SB-REC-02 | UT-26, HIL-16 |
| SB-REC-03 | EM-10 |
| SB-REC-04 | HIL-16 |
| SB-REC-05 | EM-07, FI-05, HIL-16 |
| SB-REC-06 | UT-35, EM-10 |
| SB-MEAS-01 | UT-43, EM-12 |
| SB-MEAS-02 | UT-43 |
| SB-MEAS-03 | EM-12 |
| SB-MEAS-04 | HIL-04 |
| SB-MEAS-05 | HIL-18 |
| SB-WDG-01 | HIL-05, HIL-10 |
| SB-WDG-02 | HIL-15 |
| SB-WDG-03 | HIL-15 |
| SB-MPU-01 | UT-41, HIL-13 |
| SB-MPU-02 | HIL-13 |
| SB-SIZE-01 | CI-04 |
| SB-SIZE-02 | CI-04, HIL-04 |
| SB-PERF-01 | HIL-04, LA-01 |
| SB-PERF-02 | HIL-06, HIL-07 |
| SB-FI-01 | LA-03 |
| SB-FI-02 | UT-12, FI-01 |
| SB-FI-03 | FI-02 |
| SB-FI-04 | FI-04, LA-04 |
| SB-FI-05 | FI-01 to FI-04 (CSV present and complete) |
| SB-FI-06 | FI-06 to FI-15 |
| SB-CMP-01 | HIL-20 |
| SB-CMP-02 | HIL-20 |
| SB-CMP-03 | HIL-20 (document review at M10) |
| SB-QA-01 | CI-01 |
| SB-QA-02 | CI-03 |
| SB-QA-03 | CI-05 |
| SB-QA-04 | CI-06, FZ-01, FZ-02, FZ-03, FZ-04 |
| SB-QA-05 | CI-09 |
| SB-QA-06 | CI-10, CI-11 |
