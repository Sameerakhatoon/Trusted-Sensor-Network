# Key ceremony

The procedure for creating the three production root keys and the first certified signing keys. The
script is `tools/ceremony/ceremony.py`; this document is the human part around it. No production key
has been generated yet; the procedure has been exercised only as the dry run TOOL-05 runs in CI. Until
v0.2.3 the script certified only the image key and wrote no C table; it now does every step below.

## Roles

- **Operator**: runs the script and handles the media.
- **Two witnesses**: check every step against this document, read out fingerprints, sign the transcript.
- Nobody holds more than one root's backup media after the ceremony.

## Equipment

- An air-gapped laptop booted from a read-only, checksummed live image, with this repository at a signed
  tag copied in on write-once media. No network hardware enabled.
- Three sets of encrypted backup media (one per root), tamper-evident bags, a printer.
- Optionally an HSM or smart cards for the roots; `tsnsign` addresses keys by PKCS#11 URI.

## Steps

1. Witnesses check the live image and repository checksums against values published before the ceremony.
2. `ceremony.py` generates root 0, root 1 and root 2. Each private key is written encrypted to its own
   backup media; the passphrases are split between the witnesses.
3. The script prints each root public key and the fingerprint of the table (`sha256:` over the three
   keys). Both witnesses read them aloud and write them on the transcript.
4. The script generates and certifies the first image key (usage APP and GOLDEN, serial 1, signed by
   root 0) and the first DIAG key (usage DIAG, serial 9, root 0), and checks each certificate against
   root 0's public key before going on. The signing keys' private halves go to the HSM used by CI, not
   to backup media.
5. The script writes `roots.json` and `root_keys_prod.c`, generated from the three root public keys only
   (the same generator as `tsnsign roots`), and the transcript with every fingerprint, both certificate
   hashes and the hash of `root_keys_prod.c`. These, `image-k1.kcrt`, `diag-d1.kcrt` and the signed
   transcript are the only outputs that leave the room: `root_keys_prod.c` is committed as
   `lib/keys/root_keys_prod.c`, the rest under `docs/ceremonies/`.

The script writes everything to its `--out` directory and refuses one inside the repository, so a private
key cannot land in a working tree by accident. CI-13 (`scripts/ci-keys.sh`, run by the release check and
the workflow) fails on any file outside `keys/dev/` that is named like a private key or passphrase or holds
a PEM private key, and `.gitignore` hides such files. TOOL-05 runs the whole procedure with `--dry-run` in
a temporary directory and checks both certificates, the C table and a production image signed with the
new image key.
6. The laptop's storage is wiped; the backup media are sealed and stored in separate places.

## After the ceremony

- The production build picks up `lib/keys/root_keys_prod.c` automatically (`lib/CMakeLists.txt`); until
  it exists, a prod build links the dev table, which refuses every dev certificate because they carry the
  DEV flag.
- The build prints the root table fingerprint; a reviewer compares it with the transcript.
- Root 2 is not used until roots 0 and 1 are retired; revoking a root needs a release signed through a
  higher root (docs/image-format.md, REVOKE_ROOTS).
