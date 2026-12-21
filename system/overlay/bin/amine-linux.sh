#!/system/bin/sh
# AMINE OS — enter the real Linux userland. Prefers Kali (full pentest tools),
# falls back to Alpine. Needs root (we own the system; shipped as the root launch
# path for our terminal). First run sets up mounts, DNS and shell. Idempotent.
# Usage: amine-linux.sh [-c "command"]   (no args = interactive shell)
KALI=/data/amine/kali
ALPINE=/data/amine/linux
if [ -x "$KALI/bin/bash" ] || [ -x "$KALI/usr/bin/bash" ]; then
    ROOT="$KALI"; SH=/bin/bash
elif [ -x "$ALPINE/bin/busybox" ]; then
    ROOT="$ALPINE"; SH=/bin/sh
else
    echo "No Linux rootfs installed (looked in $KALI, $ALPINE)"; exit 1
fi

for m in proc sys dev dev/pts; do
    mkdir -p "$ROOT/$m" 2>/dev/null
    mountpoint -q "$ROOT/$m" 2>/dev/null || mount --bind "/$m" "$ROOT/$m" 2>/dev/null
done
mkdir -p "$ROOT/root" 2>/dev/null
printf 'nameserver 1.1.1.1\nnameserver 8.8.8.8\n' > "$ROOT/etc/resolv.conf" 2>/dev/null
[ -x "$ROOT/bin/busybox" ] && "$ROOT/bin/busybox" --install -s 2>/dev/null

exec chroot "$ROOT" "$SH" -c '
export PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
export HOME=/root TERM=xterm-256color LANG=C.UTF-8
export PS1="\[\e[1;32m\]amine-linux\[\e[0m\]:\w # "
cd /root
exec "$0" "$@"' "$SH" "$@"
