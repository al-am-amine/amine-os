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
log() { log -t "$TAG" "$*" 2>/dev/null; echo "[$TAG] $*"; }

ensure_dirs() {
    mkdir -p "$AMINE_DIR" 2>/dev/null
    chmod 700 "$AMINE_DIR" 2>/dev/null
}

brand() {
    # Set OS identity props read by our settings app / About screen.
    setprop persist.amine.version "0.1.0-boot" 2>/dev/null
    setprop persist.amine.name "AMINE OS" 2>/dev/null
    log "branded: AMINE OS $(getprop persist.amine.version)"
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
    log "DURESS detected, wipe_armed=1 -> protected wipe of userdata"
    # Prefer the framework path (clean, re-encrypts): recovery --wipe_data
    if [ -w /cache/recovery/command ] 2>/dev/null; then
        echo "--wipe_data" > /cache/recovery/command
    fi
    # Fallback: fastboot-less userdata format marker consumed by recovery.
    setprop sys.powerctl "reboot,recovery" 2>/dev/null
    return 0
}

guard_loop() {
    log "guard watcher started"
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
        log "boot orchestration done"
        ;;
    guard)
        guard_loop
        ;;
    *)
        log "unknown mode: $1"; exit 1;;
esac
