# AMINE OS — build our boot.img from a base kernel image + our ramdisk overlay.
# Base kernel = the device's known-good kernel (stock KERNEL.img, same SoC) so
# we never ship an unproven kernel binary. We only swap/overlay the ramdisk and
# rebrand. Output: build\out\amine-boot.img.
param(
  [string]$Base = "$PSScriptRoot\..\firmware-stock\KERNEL.img"
)
$ErrorActionPreference = "Stop"
$root = Resolve-Path "$PSScriptRoot\.."
$tools = "$root\tools"
$out   = "$root\build\out"; New-Item -Force -ItemType Directory $out | Out-Null
$work  = "$root\build\work"; Remove-Item -Recurse -Force $work -ErrorAction Ignore; New-Item -ItemType Directory $work | Out-Null

function Die($m){ Write-Host "ERROR: $m" -ForegroundColor Red; exit 1 }
if (!(Test-Path $Base)) { Die "base kernel image not found: $Base  (stage stock KERNEL.img first — see docs/MORNING.md)" }

Write-Host "1/4 unpack base boot image" -ForegroundColor Cyan
python "$tools\bootimg.py" unpack "$Base" "$work\boot"
if ($LASTEXITCODE){ Die "unpack failed" }

Write-Host "2/4 unpack ramdisk" -ForegroundColor Cyan
python "$tools\cpio_ramdisk.py" unpack "$work\boot\ramdisk.img" "$work\rd"
if ($LASTEXITCODE){ Die "ramdisk unpack failed (lz4? see tool output)" }

Write-Host "3/4 overlay our files into ramdisk" -ForegroundColor Cyan
Copy-Item -Recurse -Force "$root\boot\ramdisk-overlay\*" "$work\rd" -ErrorAction Ignore
python "$tools\cpio_ramdisk.py" pack "$work\rd" "$work\boot\ramdisk.new" --gzip
if ($LASTEXITCODE){ Die "ramdisk pack failed" }

Write-Host "4/4 repack boot image" -ForegroundColor Cyan
python "$tools\bootimg.py" repack "$work\boot" "$out\amine-boot.img"
if ($LASTEXITCODE){ Die "repack failed" }

$sz = (Get-Item "$out\amine-boot.img").Length
Write-Host "`nBUILT: $out\amine-boot.img  ($([math]::Round($sz/1MB,2)) MB)" -ForegroundColor Green
Write-Host "Next: scripts\flash-boot.ps1 (needs firmware-stock\KERNEL.img staged as fallback)"
