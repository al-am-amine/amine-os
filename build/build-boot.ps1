# AMINE OS — build our boot.img from a base kernel image + our ramdisk overlay.
# Base kernel = the device's known-good kernel (stock KERNEL.img, same SoC) so
# we never ship an unproven kernel binary. We only swap/overlay the ramdisk and
# rebrand. Output: build\out\amine-boot.img.
param(
  # Default base = the kernel image we dd'd off THIS device (known-good, no
  # download). Falls back to a staged stock KERNEL.img if the backup is absent.
  [string]$Base = "$PSScriptRoot\..\backup-device\partitions\kernel.img"
)
$ErrorActionPreference = "Stop"
$root = Resolve-Path "$PSScriptRoot\.."
$tools = "$root\tools"
if (!(Test-Path $Base)) { $Base = "$root\firmware-stock\KERNEL.img" }
$out   = "$root\build\out"; New-Item -Force -ItemType Directory $out | Out-Null
$work  = "$root\build\work"; Remove-Item -Recurse -Force $work -ErrorAction Ignore; New-Item -ItemType Directory $work | Out-Null

function Die($m){ Write-Host "ERROR: $m" -ForegroundColor Red; exit 1 }
if (!(Test-Path $Base)) { Die "base kernel image not found: $Base  (dd it off the device or stage stock KERNEL.img — see docs/MORNING.md)" }

Write-Host "1/4 unpack base boot image" -ForegroundColor Cyan
python "$tools\bootimg.py" unpack "$Base" "$work\boot"
if ($LASTEXITCODE){ Die "unpack failed" }

# This device's boot (kernel partition p31) is KERNEL-ONLY (system-as-root,
# ramdisk_size=0), so there is no boot ramdisk to overlay — our userland lives
# in the system overlay instead. If a future base DOES carry a ramdisk, we
# overlay it; otherwise we rewrap the stock kernel unchanged (still our own,
# reproducible boot image).
if (Test-Path "$work\boot\ramdisk.img") {
  Write-Host "2/4 unpack ramdisk" -ForegroundColor Cyan
  python "$tools\cpio_ramdisk.py" unpack "$work\boot\ramdisk.img" "$work\rd"
  if ($LASTEXITCODE){ Die "ramdisk unpack failed (lz4? see tool output)" }
  Write-Host "3/4 overlay our files into ramdisk" -ForegroundColor Cyan
  Copy-Item -Recurse -Force "$root\boot\ramdisk-overlay\*" "$work\rd" -ErrorAction Ignore
  python "$tools\cpio_ramdisk.py" pack "$work\rd" "$work\boot\ramdisk.new" --gzip
  if ($LASTEXITCODE){ Die "ramdisk pack failed" }
} else {
  Write-Host "2-3/4 base is kernel-only (system-as-root); no ramdisk to overlay" -ForegroundColor DarkYellow
}

Write-Host "4/4 repack boot image" -ForegroundColor Cyan
python "$tools\bootimg.py" repack "$work\boot" "$out\amine-boot.img"
if ($LASTEXITCODE){ Die "repack failed" }

$sz = (Get-Item "$out\amine-boot.img").Length
Write-Host "`nBUILT: $out\amine-boot.img  ($([math]::Round($sz/1MB,2)) MB)" -ForegroundColor Green
Write-Host "Next: scripts\flash-boot.ps1 (needs firmware-stock\KERNEL.img staged as fallback)"
