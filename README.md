# AMINE OS

A custom phone OS for the **Huawei Nova 3e / P20 lite** (model **ANE**, SoC
**Kirin 659 / hi6250**). Successor to [al-am-amine-os](https://github.com/al-am-amine/al-am-amine-os)
(the GT-S7262 build, complete at v1.0.0). Same idea, much stronger hardware:
an encrypted vault, a hard lock, wipe-by-code (duress), and our own system
identity — not stock, not a generic GSI.

> Status: bring-up. Device fully profiled; tooling and the build/flash pipeline
> are in place and self-tested. See [docs/PLAN.md](docs/PLAN.md) for the full
> plan and [docs/MORNING.md](docs/MORNING.md) for the next on-device steps.

## What's here
```
tools/     bootimg.py, cpio_ramdisk.py, split_updateapp.py  (pure-Python, no deps, self-tested)
boot/      ramdisk overlay + branding injected into our boot image
system/    our system overlay: init service, branding, wipe-by-code watcher, apps
build/     build-boot.ps1  -> build/out/amine-boot.img
scripts/   flash-boot.ps1 (safety-railed), restore-stock.ps1 (emergency reflash)
docs/      PLAN.md, MORNING.md, SECURITY.md
```

## Safety
Single-slot device: a bad flash bootloops until reflashed. Every flash script
refuses to run without a staged stock fallback and only ever writes the
replaceable `kernel` / `recovery_ramdisk` / `system` partitions. Modem, oeminfo,
TrustZone, FRP and NV partitions are never touched.

## Build the boot image
```
# 1) stage stock KERNEL.img (see docs/MORNING.md)
# 2) build
powershell -ExecutionPolicy Bypass -File build\build-boot.ps1
# 3) verify tooling anytime
python tools\bootimg.py selftest
python tools\cpio_ramdisk.py selftest
```

Device: ANE-LX1/LX2 · bootloader user-unlocked · `flash.locked=0`.
License: for personal use on the owner's own device.
