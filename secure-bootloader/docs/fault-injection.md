# Fault injection

The power-loss and fault campaigns of spec section 6.19, where each runs, and where its results are.
Pass criterion everywhere: zero FAIL, where FAIL means no bootable image, a floor that went back, a lost
CONFIG record, or an unreadable store.

## Power cuts

| Level | Campaign | Runs on | How a cut is made | Status |
|---|---|---|---|---|
| 1 | FI-01 | host, `test/fi/fi01_campaign.c` | `flashsim` cuts before, during (1,000 torn patterns) and after every flash operation of twelve scenarios | done: 218,436 cuts (255 records per sector) and 255,510 (4 records), 0 FAIL |
| 2 | FI-02 | Renode, `test/renode/fi02_powercut.robot` | a before-write hook on FLASH_CR resets the machine before or after the Nth operation | done: 76 cuts landed, 0 FAIL (v0.2.2; earlier runs cut only 44, see results.md) |
| 2 | FI-05 | Renode, `test/renode/fi05_recovery_cut.robot` | the same hook, armed during a recovery-mode download over UART | see `test/fi/results/results.md` |
| 3 | FI-03 | board, `test/hil/test_fi_board.py`, `tools/gdb/fi03_cut.py` | gdb breakpoint after each operation starts, SRST at hit N | pending hardware |
| 4 | FI-04 | board, `tools/fi/pico_cutter` | a Pico opens a MOSFET in the 5 V supply at a random delay after a TP_FLASHOP edge | pending hardware |

FI-01's ability to fail is checked with mutants (`scripts/fi01-mutants.sh`): erasing the newest sector,
skipping the CONFIG carry-forward (only visible with 4 records per sector) and skipping the CRC check must
all produce FAIL rows.

## Negative campaigns (FI-06 to FI-15)

| ID | Fault | Where |
|---|---|---|
| FI-06 | a bit flipped in the active image | Renode (EM-10 corrupts both slots and the golden image), board |
| FI-07 to FI-09, FI-12, FI-13 | wrong chain, low counter, wrong slot, tail garbage, dev key on prod | shared vectors (host, both verifiers), board over CAN |
| FI-10, FI-11 | truncated transfer, wrong or repeated block counters, oversize blocks | host (`test_ut27_block_counter_wrap_and_repeat`, `test_fi_logical_cases`, FZ-04), board |
| FI-14 | erase of the only valid slot | host (`test_ut26_every_nrc`, `test_erase_active_when_other_confirmed`), board |
| FI-15 | ten minutes of malformed ISO-TP and COBS frames | host fuzzing (FZ-02, FZ-03), board |

## Glitches

Fault-injection hardening (`lib/fih`) raises the cost of a single skipped instruction; CI-07
(`tools/ci/fih_check.py`) checks it survives the compiler. No resistance to a characterised lab attack is
claimed (threat model, out of scope).
