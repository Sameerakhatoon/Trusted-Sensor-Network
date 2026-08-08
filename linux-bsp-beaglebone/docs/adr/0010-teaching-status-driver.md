# ADR-0010: gw-status is a teaching driver, and the watchdog is not rewritten

- Status: Accepted
- Date: 
- Spec: section 5.5 ADR-10, requirements KUI-ST-01 to KUI-ST-10

## Context

The gateway has a status LED (P8.11) and a button (P8.12), and the AM335x
has a watchdog. Mainline already covers all three jobs: `leds-gpio` with LED
triggers, `gpio-keys` for the button, and `omap_wdt` for WDT1 (the
`ti,omap3-wdt` node in `am33xx-l4.dtsi`). The project also needs to
demonstrate the kernel-user ABI: sysfs, `poll`, `ioctl` and uevents.

## Decision

- Write `gw-status` (`kernel/drivers/gw-status/`), a platform misc driver
  that owns one LED GPIO and one button GPIO and exposes `/dev/gw-status`,
  sysfs attributes, `poll`, three ioctls and a `KOBJ_CHANGE` uevent on a
  long press. A product would use `leds-gpio` and `gpio-keys` with a
  user-space daemon; this driver exists only to show the ABI.
- Do not write a watchdog driver. `omap_wdt` is used as is, and systemd owns
  `/dev/watchdog0` with `RuntimeWatchdogSec=30` and `RebootWatchdogSec=10min`
  (`rootfs-overlay/etc/systemd/system.conf.d/watchdog.conf`).
  `CONFIG_WATCHDOG_NOWAYOUT=y` keeps it from being stopped.
- U-Boot keeps WDT1 running from U-Boot proper with `CONFIG_WDT_OMAP3` and
  `CONFIG_WATCHDOG_AUTOSTART`, because SPL disables it early (see
  `docs/boot-chain.md`).

## Findings recorded while writing it

- The first version allocated its state with `devm`, which frees it at
  unbind while a process can still hold `/dev/gw-status` open. The state is
  now reference counted: each open file holds a reference; removal stops the
  timer and work items, disables the button interrupt and marks the device
  gone before deregistering; later operations return `-ENODEV`.
- The LED GPIO is written from a work item, not from the hrtimer callback,
  so GPIO controllers that sleep (`gpio-sim` under QEMU, I2C expanders) work
  as well as `gpio-omap`.

## Where the repo differs from the spec

- The spec says the driver's README states the teaching purpose. There is
  no README in `kernel/drivers/gw-status/` yet; this ADR and the commit
  message carry that statement. A README should be added.
- The `portfolio,` vendor prefix is not registered upstream, so
  `dtbs_check` reports one expected warning for the `gw-status` node.
- The long-press unit `gw-recovery.service` only switches the LED to the
  fast pattern and logs. A field recovery action is not defined yet (see
  `docs/recovery.md`).

## Alternatives considered

- `leds-gpio` plus `gpio-keys` only: the product answer, but it shows none
  of the ABI work.
- A new watchdog driver: duplicates `omap_wdt` for no gain.

## Consequences

- The UAPI header is checked on the host in C11 and C++17 (T-HOST-40, Me
  passes); the 32-bit ARM compile in the same test skips when no
  `arm-linux-gnueabihf-gcc` is installed. The driver test on `gpio-sim` (T-QEMU-07)
  passes in QEMU (stage 1); the uevent and GET_STATE checks added to it in
  stage 2 have not been rerun yet. The QEMU `virt` machine has no watchdog, so the
  systemd watchdog path is tested only on the board.
- Board tests T-HIL-24 to T-HIL-27 (LED timing, debounce, uevent, stress
  under KASAN and lockdep) are pending hardware.

## References

- Spec 04, sections 5.5 (ADR-10) and 6.8.
- `kernel/drivers/gw-status/`, `kernel/overlays/bbb-gw-status.dtso`.
