# AMINE OS — emergency restore. Reflashes the stock kernel (and optionally
# recovery/system) from staged firmware so a bad flash never bricks the phone.
# Run from fastboot. Touches ONLY the replaceable boot/system partitions, never
# modem/oeminfo/trustzone/frp.
param(
  # Default = images dd'd off this device (exact current state).
  [string]$FwDir = "$PSScriptRoot\..\backup-device\partitions",
  [switch]$All   # also restore recovery_ramdisk + system
)
$ErrorActionPreference = "Stop"
function Die($m){ Write-Host "ERROR: $m" -ForegroundColor Red; exit 1 }

$map = @{ "kernel" = "kernel.img" }
if ($All) {
  $map["recovery_ramdisk"] = "recovery_ramdisk.img"
  $map["system"]           = "system.img"
}

$dev = & fastboot devices 2>&1
if (-not $dev) { Die "no fastboot device" }

foreach ($part in $map.Keys) {
  $img = Join-Path $FwDir $map[$part]
  if (!(Test-Path $img)) { Write-Host "skip $part (missing $($map[$part]))" -ForegroundColor DarkYellow; continue }
  Write-Host "restore $part <- $($map[$part])" -ForegroundColor Cyan
  & fastboot flash $part "$img"
  if ($LASTEXITCODE -ne 0) { Die "failed restoring $part" }
}
& fastboot reboot
Write-Host "stock restore done." -ForegroundColor Green
