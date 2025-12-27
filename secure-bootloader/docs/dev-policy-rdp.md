# Readout protection policy

Which RDP level a board runs at, and why. Background: RM0090 section 3.7.3, the threat model's
section 7, and `boot/protect.c`.

| Board | RDP | WRP | Notes |
|---|---|---|---|
| Development boards | 0 | none | a dev build insists on RDP 0 (`optbytes_match(..., false)`), so nobody locks a board by accident |
| Test bench, protection tests | 1, temporarily | S0, S1, S11 | HIL-14 sets RDP 1 and regresses to 0, which mass-erases the flash |
| Burn board | 1, then 2 at M12 | S0, S1, S11 | HIL-19; RDP 2 is the last step and cannot be undone |
| Deployed nodes | 2 (target) | S0, S1, S11 | decided per production batch |

## Why RDP 2 for deployed nodes

At RDP 1 the option bytes can be rewritten by any code that knows the public option keys. What keeps a
compromised application from clearing WRP is only that the bootloader runs first after every reset and
locks FLASH_OPTCR until the next reset before it jumps. Anything that gets code running before that lock,
or around it, is not stopped. RDP 2 removes those paths: it freezes the option bytes and disables SWD and
the system-memory bootloader for good.

## Why not RDP 2 everywhere

A board at RDP 2 can never be debugged, reflashed by an ST-LINK, or recovered except through this
bootloader. For development and for the first field units, where a bootloader bug must be fixable with a
debugger, that cost is too high; the threat model accepts RDP 1 plus the lock until reset for them.

## What none of this stops

Glitching the RDP check is published for STM32 parts; this project claims no resistance to it.
