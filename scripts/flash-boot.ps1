# AMINE OS — flash our boot image to the `kernel` partition (ANE boot slot).
# SAFETY: refuses to flash unless a stock fallback image is staged, so a
# bootloop is always one command away from recovery. Run with the phone in
# fastboot (adb reboot bootloader). Flashes ONLY the kernel partition.
param(
  [string]$Boot    = "$PSScriptRoot\..\build\out\amine-boot.img",
  # Fallback = the exact kernel image we dd'd off this device; restores the
  # current working boot verbatim if ours bootloops.
  [string]$Fallback= "$PSScriptRoot\..\backup-device\partitions\kernel.img",
  [switch]$Yes
)
$ErrorActionPreference = "Stop"
$fastboot = "fastboot"

function Die($m){ Write-Host "ERROR: $m" -ForegroundColor Red; exit 1 }

if (!(Test-Path $Boot))     { Die "our boot image not found: $Boot (build it first: build\build-boot.ps1)" }
if (!(Test-Path $Fallback)) { Die "stock fallback KERNEL.img not staged: $Fallback. Refusing to flash without a recovery image." }

Write-Host "Device check..." -ForegroundColor Cyan
$dev = & $fastboot devices 2>&1
if (-not $dev) { Die "no fastboot device. On the phone: adb reboot bootloader" }
Write-Host $dev

$lock = & $fastboot oem lock-state info 2>&1 | Out-String
Write-Host $lock
if ($lock -notmatch "USER LockState: UNLOCKED") { Die "bootloader not user-unlocked; flashing would fail" }

$sz = (Get-Item $Boot).Length
Write-Host "`nAbout to flash:" -ForegroundColor Yellow
Write-Host "  $Boot  ($([math]::Round($sz/1MB,2)) MB)  ->  partition 'kernel'"
Write-Host "  fallback ready: $Fallback"
if (-not $Yes) {
  $a = Read-Host "Type FLASH to proceed"
  if ($a -ne "FLASH") { Die "aborted" }
}

& $fastboot flash kernel "$Boot"
if ($LASTEXITCODE -ne 0) { Die "flash failed (exit $LASTEXITCODE). Device untouched if 'Writing' never started; else run restore-stock.ps1" }

Write-Host "`nFlashed. Rebooting..." -ForegroundColor Green
& $fastboot reboot
Write-Host "Watch the phone. If it bootloops >2 min, run:  scripts\restore-stock.ps1" -ForegroundColor Yellow
