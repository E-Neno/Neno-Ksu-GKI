#!/system/bin/sh
set -eu

MODDIR=${0%/*}
DATA=/data/vendor/membridge
LOG=$DATA/product.log
CTL=$DATA/bin/membridge-productctl
CTL_LABEL=u:object_r:vendor_membridge_tool_exec:s0
CTL_SOURCE=

# The packaged controller is the only trusted source for the active copy.
# Prefer the current module layout and fall back to the legacy vendor layout.
for candidate in "$MODDIR/system/vendor/bin/membridge-productctl" \
        "$MODDIR/vendor/bin/membridge-productctl"; do
    if [ -f "$candidate" ] && [ -x "$candidate" ]; then
        CTL_SOURCE=$candidate
        break
    fi
done

file_context() {
    ls -Zd "$1" 2>/dev/null | awk 'NR == 1 { print $1 }'
}

sha256_file() {
    sha256sum "$1" | awk 'NR == 1 { print $1 }'
}

verify_executable() {
    path=$1
    label=$2
    [ -f "$path" ] || return 1
    [ -x "$path" ] || return 1
    [ "$(file_context "$path")" = "$label" ] || return 1
}

install_exec_atomic() {
    src=$1
    dst=$2
    label=$3
    tmp="$dst.new.$$"

    rm -f "$tmp"
    cp "$src" "$tmp" || { rm -f "$tmp"; return 1; }
    chown 0:0 "$tmp" || { rm -f "$tmp"; return 1; }
    chmod 0755 "$tmp" || { rm -f "$tmp"; return 1; }
    chcon "$label" "$tmp" || { rm -f "$tmp"; return 1; }
    [ "$(file_context "$tmp")" = "$label" ] || { rm -f "$tmp"; return 1; }
    [ "$(sha256_file "$src")" = "$(sha256_file "$tmp")" ] || {
        rm -f "$tmp"
        return 1
    }
    mv -f "$tmp" "$dst" || { rm -f "$tmp"; return 1; }
    chcon "$label" "$dst" || return 1
    verify_executable "$dst" "$label" || return 1
    [ "$(sha256_file "$src")" = "$(sha256_file "$dst")" ]
}

require_productctl_ready() {
    [ -n "$CTL_SOURCE" ] || {
        echo "membridge product: packaged membridge-productctl is missing" >>"$LOG"
        return 1
    }

    if ! verify_executable "$CTL" "$CTL_LABEL" || \
            [ "$(sha256_file "$CTL_SOURCE")" != "$(sha256_file "$CTL")" ]; then
        echo "membridge product: repairing active membridge-productctl atomically" >>"$LOG"
        install_exec_atomic "$CTL_SOURCE" "$CTL" "$CTL_LABEL" || {
            echo "membridge product: active membridge-productctl failed integrity/label verification" >>"$LOG"
            return 1
        }
    fi

    verify_executable "$CTL" "$CTL_LABEL" || {
        echo "membridge product: refusing service start with invalid membridge-productctl label" >>"$LOG"
        return 1
    }
    [ "$(sha256_file "$CTL_SOURCE")" = "$(sha256_file "$CTL")" ] || {
        echo "membridge product: refusing service start with unexpected membridge-productctl hash" >>"$LOG"
        return 1
    }
}

[ -f "$DATA/install.ready" ] || exit 0
require_productctl_ready

if [ -f "$DATA/credentials.pending" ]; then
    "$CTL" credentials-rollback >>"$LOG" 2>&1 || exit 0
fi
[ ! -f "$DATA/credentials.revoked" ] || {
    echo "membridge product: Host credentials are revoked" >>"$LOG"
    exit 0
}

# SoftAP boot reconcile only cleans stale project-owned state when the
# hotspot is absent; it never starts the hotspot.
"$CTL" softap-boot-reconcile >>"$LOG" 2>&1 || {
    echo "membridge product: SoftAP boot reconcile failed" >>"$LOG"
}

setprop ctl.start vendor.membridge_worker
n=0
while [ "$n" -lt 50 ]; do
    [ "$(getprop init.svc.vendor.membridge_worker)" = running ] &&
        [ -S /dev/socket/membridge_v2 ] && break
    n=$((n + 1))
    sleep 0.1
done
[ "$(getprop init.svc.vendor.membridge_worker)" = running ] || {
    echo "membridge product: worker failed to start" >>"$LOG"
    exit 0
}

setprop ctl.start vendor.membridge_tls_proxy
n=0
while [ "$n" -lt 50 ]; do
    [ "$(getprop init.svc.vendor.membridge_tls_proxy)" = running ] && break
    n=$((n + 1))
    sleep 0.1
done
[ "$(getprop init.svc.vendor.membridge_tls_proxy)" = running ] || {
    echo "membridge product: loopback proxy failed to start" >>"$LOG"
    exit 0
}

setprop ctl.start vendor.membridge_softap_watchdog
if [ "$(getprop init.svc.vendor.membridge_softap_watchdog)" != running ]; then
    echo "membridge product: SoftAP watchdog failed to start" >>"$LOG"
fi

# LAN is an optional client-side data plane. Boot reconcile only re-applies a
# previously requested LAN config; it never enables Wi-Fi or invents a peer.
# KernelSU service.sh can race init's late import of module initrc files, so
# retry the same control operations for a bounded window instead of leaving a
# stale lan.state behind after reboot.
"$CTL" lan-boot-reconcile >>"$LOG" 2>&1 || {
    echo "membridge product: LAN boot reconcile failed" >>"$LOG"
}
lan_setup_started=0
lan_watchdog_started=0
n=0
while [ "$n" -lt 20 ]; do
    if [ -r "$DATA/lan.config" ]; then
        setprop ctl.start vendor.membridge_lan_setup || true
        [ "$(getprop init.svc.vendor.membridge_lan_setup)" = running ] && lan_setup_started=1
    fi
    setprop ctl.start vendor.membridge_lan_watchdog || true
    [ "$(getprop init.svc.vendor.membridge_lan_watchdog)" = running ] && {
        lan_watchdog_started=1
        break
    }
    n=$((n + 1))
    sleep 1
done
[ "$lan_setup_started" = 1 ] || {
    echo "membridge product: LAN setup service not running during boot reconcile window" >>"$LOG"
}
[ "$lan_watchdog_started" = 1 ] || {
    echo "membridge product: LAN watchdog failed to start" >>"$LOG"
}

echo "membridge product: loopback bridge ready" >>"$LOG"