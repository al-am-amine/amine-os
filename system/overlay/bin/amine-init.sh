#!/system/bin/sh
# AMINE OS boot orchestrator. Runs as an init service (see etc/init/amine.rc).
# Modes: boot (one-shot at boot_completed), guard (duress/wipe-by-code watcher).
#
# Design notes:
# - No network, no telemetry. Everything local.
# - Idempotent: safe to run every boot.
# - All destructive actions gated behind an explicit, stored intent so a stray
#   value can never wipe the phone. See wipe_check().

TAG=amine
AMINE_DIR=/data/amine
CONF=$AMINE_DIR/amine.conf
# Call the log binary explicitly; a function named `log` would recurse forever.
alog() { /system/bin/log -t "$TAG" "$*" 2>/dev/null; echo "[$TAG] $*"; }

ensure_dirs() {
    mkdir -p "$AMINE_DIR" 2>/dev/null
    chmod 700 "$AMINE_DIR" 2>/dev/null
}

brand() {
    # Set OS identity props read by our settings app / About screen.
    setprop persist.amine.version "0.1.0-boot" 2>/dev/null
    setprop persist.amine.name "AMINE OS" 2>/dev/null
    alog "branded: AMINE OS $(getprop persist.amine.version)"
}

# wipe-by-code: the user configures a DURESS code distinct from the real PIN.
# When that code is entered (surfaced to us via persist.amine.duress=1, set by
# the lockscreen hook app), we perform a protected wipe of /data only.
# Guard rails:
#   - requires persist.amine.wipe_armed=1 (set during setup, never by default)
#   - requires the duress flag AND a nonce match to avoid replay
wipe_check() {
    [ "$(getprop persist.amine.wipe_armed)" = "1" ] || return 1
    [ "$(getprop persist.amine.duress)" = "1" ] || return 1
    # Replay guard: the lockscreen hook writes a fresh nonce beside the duress
    # flag; we require it to differ from the last one we consumed. A stale/empty
    # nonce (e.g. a flag left set across a reboot) does NOT wipe.
    nonce="$(getprop persist.amine.duress_nonce)"
    last=""; [ -f "$AMINE_DIR/.wipe_nonce" ] && last="$(cat "$AMINE_DIR/.wipe_nonce" 2>/dev/null)"
    if [ -z "$nonce" ] || [ "$nonce" = "$last" ]; then
        return 1
    fi
    alog "DURESS detected, wipe_armed=1, fresh nonce -> protected wipe of userdata"
    # Store the Bootloader Control Block / recovery command, fail-closed:
    # mkdir unconditionally, write, and VERIFY the file holds --wipe_data before
    # we consume the nonce or reboot. If the write cannot be verified, we do NOT
    # report success and do NOT reboot — the duress attempt simply retries.
    mkdir -p /cache/recovery 2>/dev/null
    printf '%s\n' "--wipe_data" "--reason=amine_duress" > /cache/recovery/command 2>/dev/null
    if ! grep -q -- "--wipe_data" /cache/recovery/command 2>/dev/null; then
        alog "wipe command could not be stored; aborting without reboot"
        return 1
    fi
    echo "$nonce" > "$AMINE_DIR/.wipe_nonce" 2>/dev/null
    sync
    setprop sys.powerctl "reboot,recovery" 2>/dev/null
    return 0
}

guard_loop() {
    alog "guard watcher started"
    while true; do
        wipe_check && break
        sleep 2
    done
}

ensure_dirs
case "$1" in
    boot)
        brand
        [ "$(getprop persist.amine.guard)" = "1" ] && setprop ctl.start amine_guard
        alog "boot orchestration done"
        ;;
    guard)
        guard_loop
        ;;
    *)
        alog "unknown mode: $1"; exit 1;;
esac
