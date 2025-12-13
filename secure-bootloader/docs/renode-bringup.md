# Bringing a node up in Renode with a valid boot state

For repos that run their application in Renode and need what a real node has after the bootloader
ran: a provisioned boot state store, the boot share, and (for update tests) the real root table.
Both options use this repo at a pinned tag and its `fw-dev` build (`cmake --preset fw-dev &&
cmake --build --preset fw-dev`).

## Option A (recommended): the bootloader in front of the application

Exactly what EM-01 does. The application image must be signed for its slot (`tsnsign sign
--slot A`, docs/image-format.md section 6 for the linker contract).

```
mach create "node"
machine LoadPlatformDescription @<repo1>/tests/renode/bm-overlay.repl
sysbus Unregister sysbus.rom1
machine LoadPlatformDescriptionFromString "sysmem: Python.PythonPeripheral @ sysbus 0x1FFF7800 { size: 0x240; initable: true; filename: \"<this repo>/tools/renode/sysmem.py\" }"
machine LoadPlatformDescriptionFromString "adc1: Python.PythonPeripheral @ sysbus 0x40012000 { size: 0x400; initable: true; filename: \"<this repo>/tools/renode/adc_stub.py\" }"
include @<repo1>/tests/renode/models/bm_models.resc
include @<this repo>/tools/renode/reset_macro.resc
sysbus LoadELF @<this repo>/build/fw-dev/firmware/bootloader.elf
cpu VectorTableOffset 0x08000000
sysbus LoadBinary @app_A.tsn 0x08020000
sysbus LoadBinary @<this repo>/build/fw-dev/firmware/golden.tsn 0x080E0000
start
```

`tools/renode/node.resc` is the same setup as a script. The first boot finds a blank (in Renode:
all-zero) store, writes the PROVISION record with slot A CONFIRMED, fills the boot share at
`0x2001F800` (mode 1, five measurement events) and jumps to the application. The two Python
peripherals are required: without `sysmem.py` the flash size register reads 0 and every image is
refused with HW_ID; without `adc_stub.py` the VDD gate refuses flash writes.

For a signed download, trial and confirm (repo 3's T-RENODE-03): the application receives the
image over UDS, writes it to the other slot, calls `bs_mark_empty()` then `bs_mark_pending()` with
the image digest, and resets; the bootloader verifies it, boots it as a trial (boot share mode 2),
the new image calls `bs_confirm_current()`, and the next boot commits it. EM-05's CYCLE test
application (`firmware/testapp/testapp.c`) does exactly this in a loop and is a working reference.

## Option B: a store image, no bootloader

For application tests that only need `lib/bootstate` to find a valid record:

```
python3 <this repo>/tools/renode/make_store.py --slot-a app_A.tsn --golden --node 1 --out store.bin
```

and in the `.resc`, before `start`: `sysbus LoadBinary @store.bin 0x08008000`. The image covers S2
(header, one STATE record, optionally a CONFIG record) and S3 (erased). `--state-a TRIAL` writes a
record in which slot A is on its first trial, so `bs_confirm_current()` succeeds; the default
`CONFIRMED` matches a committed node. There is no boot share in this option (nothing writes it), and
nothing re-verifies the application, so it is not a test of the update path.

## Root keys

Link `tsn::root_keys` (`lib/keys/`, `add_subdirectory(<this repo>/lib)`) to get the table the
bootloader trusts: the dev table from `keys/dev/roots.json` in dev builds, the ceremony's table in a
production build once it exists. `tsn_root_profile` names which one was linked.
