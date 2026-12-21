#!/system/bin/sh
# AMINE OS — enter the real Linux userland. Prefers Kali (full pentest tools),
# falls back to Alpine. Needs root (we own the system; shipped as the root launch
# path for our terminal). Binds proc/sys/dev + a fresh devpts.
# Usage: amine-linux.sh [-c "command"]   (no args = interactive shell)
#
# NOTE: Android's own /dev/pts is mounted ptmxmode=000, so /dev/ptmx cannot
# allocate PTYs; a fresh devpts with ptmxmode=0666 fixes that for root. Under
# AMINE OS the init service mounts it cleanly; on the stock GSI, binding over the
# shared /dev is best-effort. Non-PTY use (apt, nmap, scripts) works regardless.
KALI=/data/amine/kali
ALPINE=/data/amine/linux
if [ -x "$KALI/bin/bash" ] || [ -x "$KALI/usr/bin/bash" ]; then
    ROOT="$KALI"; SH=/bin/bash
elif [ -x "$ALPINE/bin/busybox" ]; then
    ROOT="$ALPINE"; SH=/bin/sh
else
    echo "No Linux rootfs installed (looked in $KALI, $ALPINE)"; exit 1
fi

mp() { mountpoint -q "$1" 2>/dev/null; }
for m in proc sys dev; do
    mkdir -p "$ROOT/$m"
    mp "$ROOT/$m" || mount --bind "/$m" "$ROOT/$m" 2>/dev/null
done
# Fresh devpts so root can allocate PTYs (host /dev/pts is ptmxmode=000).
mkdir -p "$ROOT/dev/pts"
mp "$ROOT/dev/pts" || mount -t devpts devpts "$ROOT/dev/pts" -o mode=0620,ptmxmode=0666 2>/dev/null
mkdir -p "$ROOT/root"
printf 'nameserver 1.1.1.1\nnameserver 8.8.8.8\n' > "$ROOT/etc/resolv.conf" 2>/dev/null
[ -x "$ROOT/bin/busybox" ] && "$ROOT/bin/busybox" --install -s 2>/dev/null

exec chroot "$ROOT" "$SH" -c '
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/root TERM=xterm-256color LANG=C.UTF-8
export PS1="\[\e[1;32m\]amine-linux\[\e[0m\]:\w # "
cd /root
exec "$0" "$@"' "$SH" "$@"
