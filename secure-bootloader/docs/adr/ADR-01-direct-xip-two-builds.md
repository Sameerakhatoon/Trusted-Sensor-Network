# ADR-01: Direct execute-in-place from either slot, with two builds per release

Status: Accepted

## Context
The F407 has one flash bank. SYSCFG can remap only system memory, SRAM or FSMC to address 0; the
BFB2 bank swap exists only on the 2 MB F42x/F43x parts (RM0090 s3, s9). Slot sectors are 128 KB, an
erase takes about 1 s and up to 2 s at x32 parallelism (DS8626 flash timing table), and SRAM (128 KB
plus 64 KB CCM) is smaller than a 384 KB slot.

## Options
1. Overwrite: download into B, copy over A, always run A. One build, but no instant rollback and six
   128 KB erases per update.
2. Swap (MCUboot swap-using-move or -offset): one build, rollback by swapping back, but an extra
   sector, a swap status area, several erases per update and the most complex resumable code.
3. Position-independent code: GCC `-fpic -msingle-pic-base`; the vector table holds absolute
   addresses, the GOT must be relocated, const function-pointer tables break. MCUboot marks PIC
   "not supported".
4. Direct-XIP with two builds: link the application at 0x08020200 and at 0x08080200, sign both,
   send the one for the inactive slot (MCUboot direct-xip works the same way).
5. RAM load: impossible for 384 KB.

## Decision
Option 4.

## Consequences
Installing never touches the running slot, so only small metadata writes are power-unsafe, and
FI-01 proves those. Rollback is one record. Each update erases three sectors, the minimum. The cost
is two artifacts per release; the header carries `load_addr` and `slot_id`, and SB-IMG-07 refuses a
mismatch, so a wrong choice cannot brick a node (EM-04, FI-09).
