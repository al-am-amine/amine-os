# AMINE OS — real Linux terminal (design)

A first-class feature: a real Linux shell on the phone, ours, not a repackaged
third-party app.

## Approach
Two layers, both shipped in our system overlay:
1. **Terminal app** (`com.amine.terminal`): a native terminal emulator (PTY +
   a Compose/Canvas view). Reuses the AOSP `Terminal` / `terminal-emulator`
   building blocks; our UI, our theme (gold/orange), our keybindings. Built with
   the Android SDK (needs the SDK — a gated download, see MORNING.md).
2. **Linux userland** (`/data/amine/linux`): a real distro rootfs run via
   **proot** (no root needed) or chroot (we have root). Default **Alpine**
   (musl, ~5 MB) like al-am-amine-os; Debian optional. The rootfs tarball is a
   download (gated) — fetch when allowed, then it is unpacked once on first run.

## Why proot + rootfs (not just a busybox)
The user wants a *real* Linux: apt/apk, python, gcc, ssh, nmap, etc. A static
busybox gives a shell but no package manager. proot maps our app's data dir as
`/` for the guest and fakes root, so `apk add` works with no kernel changes and
no risk to the Android system.

## Integration points
- Launcher entry + a quick-tile.
- `amine-init.sh` ensures `/data/amine/linux` perms on boot.
- Vault can mount an encrypted overlay for the Linux home (sensitive work).

## Status (updated)
- **Kali GNU/Linux Rolling PROVEN on device**: installed /data/amine/kali, `apt update` reaches Kali repos, `apt install nmap` + `nmap -F localhost` run on Kirin 659 via root chroot. Launcher amine-linux.sh prefers Kali (else Alpine). Install: scripts/install-kali.ps1.
- **App terminal**: own PTY (app/jni/term.c) + VT100/ANSI view. EMUI blocks /dev/ptmx for non-system apps (errno 19) so the app uses a pipe-shell fallback today; the full PTY+Kali path runs when the app is a system app / has root (our system).
- **Real Alpine Linux 3.21 PROVEN running on the device** via `system/overlay/bin/amine-linux.sh` (root chroot): `apk`, busybox, `uname -sm` = Linux aarch64. Install with `scripts/install-linux.ps1`.
- App↔Linux bridge: the terminal app runs as a normal app; entering the chroot needs root, so our system ships a restricted root launch path for it (next increment). The Android shell works in the app today.

## Original design
- Design fixed here. App source + rootfs need the SDK/NDK and a rootfs download
  (gated by auto-mode; allow when prompted). Compilation can also run as a cloud
  job, with the built APK pulled here and installed into the system overlay.
