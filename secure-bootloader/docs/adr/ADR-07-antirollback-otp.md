# ADR-07: Anti-rollback in flash metadata, with an OTP floor in production

Status: Accepted

## Options
Flash metadata only (AT-4 can erase it), RTC backup registers (lost without VBAT; the Discovery ties
VBAT to VDD), an external secure element counter (stretch), the F407's 512-byte OTP as a
thermometer (RM0090 s3.8: never erasable).

## Decision
The metadata holds the exact floor; production also programs one OTP byte per increment. The
effective floor is the maximum of the two; flash is written first, OTP catches up after (a cut in
between is repaired at the next boot). Dev boards never write OTP; the dev build has no OTP write
code at all (SB-CTR-07).
