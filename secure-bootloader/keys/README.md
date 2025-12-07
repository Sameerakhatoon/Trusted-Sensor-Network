# Keys

`dev/` holds the DEV-INSECURE hierarchy. The private keys are committed on purpose: anyone can
sign a dev image, and that is fine, because every dev certificate carries the DEV flag and the
production bootloader refuses DEV certificates (SB-KEY-03, reason 0x10 DEV_KEY), and because the
dev bootloader compiles in only the dev roots.

| File | What |
|---|---|
| `dev-root0..2.pem/.pub` | the three dev roots (unencrypted) |
| `roots.json` | the three root public keys and their fingerprint; source of `lib/keys/root_keys_dev.c` |
| `dev-image-k1.pem`, `dev-image-k1.kcrt` | image key K1, certified by root 0, APP and GOLDEN, serial 1 |
| `dev-image-k2.pem`, `dev-image-k2-r1.kcrt` | image key K2, certified by root 1, APP, serial 2 |
| `dev-diag-d1.pem`, `dev-diag-d1.kcrt` | DIAG key for UDS SecurityAccess, root 0, serial 9 |
| `make-dev-keys.sh` | regenerates all of the above (and changes every shared vector) |

Production keys never enter this repository. The roots are generated offline by
`tools/ceremony/ceremony.py`; only their public `roots.json` and the generated
`lib/keys/root_keys_prod.c` are committed, with the signed ceremony transcript in
`docs/ceremonies/`. See docs/keys.md and docs/key-ceremony.md.
