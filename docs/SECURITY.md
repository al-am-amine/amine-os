# AMINE OS — security design

Ported from al-am-amine-os and adapted to Kirin 659 / Android 14 Treble.

## Vault
- Container file `/data/amine/vault.alm`, same scheme as v1: key derivation
  **Argon2id** (16 MiB, high t), content sealed with **XChaCha20-Poly1305**
  (AEAD, random 24-byte nonce per save, authenticated).
- Native lib (C, Monocypher) exposed to an Android app via JNI. No key or
  plaintext ever leaves the device; nothing is logged.
- Wrong passphrase = AEAD auth failure = no partial decryption. No oracle.

## Lock
- Native Android lockscreen (keyguard) stays; our addition is a **duress PIN**:
  a second code that looks like a normal unlock but arms the wipe path.
- Optional anti-theft: on N failed unlocks, lock hard and (if armed) wipe.

## Wipe-by-code (duress)
Implemented in `system/overlay/bin/amine-init.sh` (`wipe_check`). Guard rails so
a stray value can never wipe:
1. `persist.amine.wipe_armed=1` — set only during explicit setup, off by default.
2. `persist.amine.duress=1` — set by the lockscreen hook with a fresh nonce when the duress
   code is entered.
3. Both required; the wipe uses the framework `--wipe_data` path (clean
   re-encrypt) rather than a raw partition erase.
Only `userdata` is wiped. Keys in `secure_storage`/TEE are left for the platform
to rotate on re-encrypt.

## Boot / verity
To run our modified (non-stock) system, AVB verification is relaxed on our
`system` only: flashed with `--disable-verity --disable-verification` against a
patched `vbmeta`, never by weakening TrustZone or the bootloader. The bootloader
is already user-unlocked (orange state); we do not re-lock it with custom keys
(Huawei does not support custom AVB keys on this platform).

## Threat model notes
- Physical-access adversary: duress wipe + encrypted vault + hard lock.
- No network trust: zero telemetry, no remote unlock server, all local.
- We never touch IMEI/modem/oeminfo, so the phone stays a legitimate device.
