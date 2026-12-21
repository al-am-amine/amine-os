# AMINE OS — install Kali Linux userland onto the device (/data/amine/kali).
# Needs `adb root`. Rootfs tarball fetched separately into linux-rootfs/
# (kali-nethunter-rootfs-minimal-arm64.tar.xz, decompressed to .tar). Not committed.
param(
  [string]$Tar = "$PSScriptRoot\..\linux-rootfs\kali-arm64.tar"
)
$ErrorActionPreference = "Stop"
if (!(Test-Path $Tar)) { Write-Host "ERROR: $Tar not found (download+unxz the Kali arm64 rootfs)" -ForegroundColor Red; exit 1 }

& adb root | Out-Null; Start-Sleep 1
Write-Host "push rootfs tar (large)" -ForegroundColor Cyan
& adb push $Tar /data/local/tmp/kali.tar
& adb push "$PSScriptRoot\..\system\overlay\bin\amine-linux.sh" /data/amine/amine-linux.sh
Write-Host "extract + flatten (tar unpacks into kali-arm64/)" -ForegroundColor Cyan
& adb shell 'rm -rf /data/amine/kali && mkdir -p /data/amine/kali && cd /data/amine/kali && tar -xf /data/local/tmp/kali.tar && if [ -d kali-arm64 ]; then mv kali-arm64/* kali-arm64/.[!.]* . 2>/dev/null; rmdir kali-arm64; fi && chmod 755 /data/amine/amine-linux.sh && rm -f /data/local/tmp/kali.tar && echo done'
Write-Host "verify" -ForegroundColor Cyan
& adb shell 'sh /data/amine/amine-linux.sh -c "grep PRETTY /etc/os-release; uname -sm"'
Write-Host "Kali ready. Enter from an adb-root shell:  sh /data/amine/amine-linux.sh" -ForegroundColor Green
