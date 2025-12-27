# Keys

The key hierarchy (ADR-06), what each key may sign, and where it lives. Formats are in
`docs/image-format.md` section 4 (KCRT); the ceremony is in `docs/key-ceremony.md`.

| Key | Count | Usage bits | Signed by | Lives | Revoked by |
|---|---|---|---|---|---|
| Root | 3 (index 0, 1, 2) | n/a | n/a (compiled in, `lib/keys/`) | offline backup media, never on a networked machine | `REVOKE_ROOTS` in a release signed through a higher root |
| Image signing key | one per release train | APP, optionally GOLDEN | a root, in a KCRT | HSM reachable from CI (PKCS#11) | `MIN_KEY_SERIAL` raising the key serial floor |
| DIAG key | per tester or gateway | DIAG | a root, in a KCRT | the tester or gateway | the same key serial floor |

Rules the verifier enforces (`lib/image/keycert.c`, `verify.c`):

- the certificate's root index names a root that is present and not revoked;
- its usage covers the image type (APP for slots, GOLDEN for S11) or, for SecurityAccess, DIAG;
- its serial is at least the key serial floor;
- a DEV certificate is refused by a production build, and the image header's DEV flag must match the
  certificate's;
- the public key is canonical and not of small order (`ed25519_port.c`); `tsnsign cert` also refuses keys
  that are not of prime order.

Floors (key serial, root revocation mask, security counters) move only when a trial is committed, and in
production are mirrored in OTP so that erasing the boot state store cannot lower them.

Development keys are in `keys/dev/`, committed and public on purpose: every dev certificate carries the
DEV flag. `keys/dev/make-dev-keys.sh` regenerates them, which also changes the dev root table in
`lib/keys/root_keys_dev.c` and every shared vector.
