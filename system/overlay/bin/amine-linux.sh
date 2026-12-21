#!/system/bin/sh
# AMINE OS — enter the real Linux (Alpine) userland.
# Needs root (we own the system; shipped as a root launch path for our terminal).
# First run: initialises applet symlinks and a resolv.conf. Idempotent.
ROOT=/data/amine/linux
[ -x "$ROOT/bin/busybox" ] || { echo "Alpine rootfs not installed at $ROOT"; exit 1; }

# bind mounts (quiet if already bound)
for m in proc sys dev; do
    mkdir -p "$ROOT/$m" 2>/dev/null
    mountpoint -q "$ROOT/$m" 2>/dev/null || mount --bind "/$m" "$ROOT/$m" 2>/dev/null
done
mkdir -p "$ROOT/root" 2>/dev/null
[ -e "$ROOT/etc/resolv.conf" ] || echo "nameserver 1.1.1.1" > "$ROOT/etc/resolv.conf"
"$ROOT/bin/busybox" --install -s 2>/dev/null

exec chroot "$ROOT" /bin/sh -c '
export PATH=/bin:/sbin:/usr/bin:/usr/sbin HOME=/root TERM=xterm-256color
export PS1="amine:\w # "
cd /root
exec /bin/sh "$@"' -- "$@"
