# AMINE OS — install the Alpine Linux userland onto the device (/data/amine/linux)
# and the launcher. Needs `adb root`. The rootfs tarball is fetched separately
# into linux-rootfs/ (see docs/TERMINAL.md); not committed.
param(
  [string]$Rootfs = "$PSScriptRoot\..\linux-rootfs\alpine-aarch64.tar.gz"
)
$ErrorActionPreference = "Stop"
function Die($m){ Write-Host "ERROR: $m" -ForegroundColor Red; exit 1 }
if (!(Test-Path $Rootfs)) { Die "rootfs not found: $Rootfs (download Alpine aarch64 minirootfs)" }

& adb root | Out-Null; Start-Sleep 1
Write-Host "push rootfs + launcher" -ForegroundColor Cyan
& adb push $Rootfs /data/local/tmp/alpine.tgz
& adb push "$PSScriptRoot\..\system\overlay\bin\amine-linux.sh" /data/local/tmp/amine-linux.sh
Write-Host "extract" -ForegroundColor Cyan
& adb shell 'mkdir -p /data/amine/linux && cd /data/amine/linux && tar -xzf /data/local/tmp/alpine.tgz && /bin/busybox --install -s 2>/dev/null; echo done'
& adb shell 'cp /data/local/tmp/amine-linux.sh /data/amine/amine-linux.sh; chmod 755 /data/amine/amine-linux.sh'
Write-Host "verify" -ForegroundColor Cyan
& adb shell 'sh /data/amine/amine-linux.sh -c "cat /etc/alpine-release; uname -sm"'
Write-Host "Linux ready. Enter it from an adb-root shell with:  sh /data/amine/amine-linux.sh" -ForegroundColor Green
