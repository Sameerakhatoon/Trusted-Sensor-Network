# Board revision and accelerometer

Status: pending hardware. Fill in when the board arrives (M0h).

| Field | Value |
|---|---|
| Silkscreen revision (MB997?-0?) | pending |
| Accelerometer package marking | pending |
| WHO_AM_I read at boot (HIL-ACC-01) | pending |
| Silicon revision (REV_ID from GET_INFO) | pending |
| Photo | `photos/01-silkscreen.jpg` (pending) |

## What to expect, from UM1472 Rev 9 Table 9 (board revision history)

| Board | Accelerometer | WHO_AM_I | Audio DAC | Driver support |
|---|---|---|---|---|
| MB997B | LIS302DL | 0x3B | CS43L22 | `acc_lis302dl` backend |
| MB997C | LIS3DSH | 0x3F | CS43L22 | `acc_lis3dsh` backend |
| MB997D (sold as STM32F407G-DISC1) | LIS3DSH | 0x3F | CS43L22 | `acc_lis3dsh` backend |
| MB997E | LIS3DSH | 0x3F | CS43L22 | `acc_lis3dsh` backend |
| MB997G | IIS2DLPC | 0x44 (IIS2DLPC datasheet, confirm) | WM8904 | detected and reported as `ACC_UNKNOWN`; needs a third backend |

The MB997G change was found during M0 (UM1472 Rev 9). It confirms the spec's warning that the newest kits carry a different sensor. If the delivered board is a G, two things change: a third `acc_ops` backend for the IIS2DLPC, and the I2C bus partner is a WM8904 (7-bit address 0x1A) instead of the CS43L22 (0x4A), with its own reset arrangement. Both are reported to the coordinator as a shared-contract item, because the node pin contract names the CS43L22 reset on PD4.
