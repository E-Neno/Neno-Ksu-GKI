#!/system/bin/sh
set -eu

MODDIR=${0%/*}
DATA=/data/vendor/membridge
TLS=$DATA/tls
TLS_PREVIOUS=$DATA/tls.previous
TLS_PENDING=$DATA/tls.pending
TLS_SEED=$DATA/tls.seed
TLS_FAILED=$DATA/tls.failed
CREDENTIAL_PENDING=$DATA/credentials.pending
CREDENTIAL_PENDING_PHASE=$DATA/credentials.pending.phase
CREDENTIAL_PENDING_REVOKED=$DATA/credentials.pending.revoked
CREDENTIAL_REVOKED=$DATA/credentials.revoked
BIN=$DATA/bin
LOG=$DATA/product.log

umask 077
mkdir -p "$DATA" "$BIN"
chown 0:0 "$DATA" "$BIN"
chmod 0700 "$DATA" "$BIN"
chcon u:object_r:vendor_membridge_data_file:s0 "$DATA" "$BIN"

copy_private() {
    src=$1
    dst=$2
    tmp="$dst.new"
    cp "$src" "$tmp"
    chown 0:0 "$tmp"
    chmod 0600 "$tmp"
    mv -f "$tmp" "$dst"
}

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

SOURCE_BIN=$MODDIR/vendor/bin
[ -d "$SOURCE_BIN" ] || SOURCE_BIN=$MODDIR/system/vendor/bin
[ -d "$SOURCE_BIN" ] || exit 1

copy_executable() {
    src=$1
    dst=$2
    label=$3
    tmp="$dst.new"
    cp "$src" "$tmp"
    chown 0:0 "$tmp"
    chmod 0755 "$tmp"
    chcon "$label" "$tmp"
    [ "$(file_context "$tmp")" = "$label" ] || {
        rm -f "$tmp"
        echo "membridge product: staged executable label verification failed: $src" >&2
        return 1
    }
    [ "$(sha256_file "$src")" = "$(sha256_file "$tmp")" ] || {
        rm -f "$tmp"
        echo "membridge product: staged executable hash verification failed: $src" >&2
        return 1
    }
    mv -f "$tmp" "$dst"
    chcon "$label" "$dst"
    verify_executable "$dst" "$label" || {
        echo "membridge product: active executable label verification failed: $dst" >&2
        return 1
    }
    [ "$(sha256_file "$src")" = "$(sha256_file "$dst")" ] || {
        echo "membridge product: active executable hash verification failed: $dst" >&2
        return 1
    }
}

copy_executable "$SOURCE_BIN/membridge_worker" "$BIN/membridge_worker" \
    u:object_r:vendor_membridge_worker_exec:s0
copy_executable "$SOURCE_BIN/membridge_gateway" "$BIN/membridge_gateway" \
    u:object_r:vendor_membridge_gateway_exec:s0
copy_executable "$SOURCE_BIN/membridge_tls_proxy" "$BIN/membridge_tls_proxy" \
    u:object_r:vendor_membridge_proxy_exec:s0
copy_executable "$SOURCE_BIN/hwbp_client" "$BIN/hwbp_client" \
    u:object_r:vendor_membridge_tool_exec:s0
copy_executable "$SOURCE_BIN/membridge-productctl" "$BIN/membridge-productctl" \
    u:object_r:vendor_membridge_tool_exec:s0

cleanup_credential_dir() {
    dir=$1
    [ -d "$dir" ] || return 0
    for name in ca-cert.pem client-allowlist.txt generation membridge.token \
            server-cert.pem server-key.pem; do
        rm -f "$dir/$name" "$dir/$name.new"
    done
    rmdir "$dir" 2>/dev/null || {
        echo "membridge product: unexpected file in $dir" >"$LOG"
        exit 1
    }
}

credential_dir_complete() {
    dir=$1
    [ -d "$dir" ] || return 1
    for name in ca-cert.pem client-allowlist.txt generation membridge.token \
            server-cert.pem server-key.pem; do
        [ -f "$dir/$name" ] || return 1
    done
    [ "$(ls -A1 "$dir" | wc -l)" -eq 6 ] || return 1
}

label_credential_dir() {
    dir=$1
    chown 0:0 "$dir"
    chmod 0700 "$dir"
    chcon u:object_r:vendor_membridge_tls_file:s0 "$dir"
    for name in ca-cert.pem client-allowlist.txt server-cert.pem server-key.pem; do
        chown 0:0 "$dir/$name"
        chmod 0600 "$dir/$name"
        chcon u:object_r:vendor_membridge_tls_file:s0 "$dir/$name"
    done
    chown 0:0 "$dir/membridge.token" "$dir/generation"
    chmod 0600 "$dir/membridge.token" "$dir/generation"
    chcon u:object_r:vendor_membridge_token_file:s0 "$dir/membridge.token"
    chcon u:object_r:vendor_membridge_data_file:s0 "$dir/generation"
}

cleanup_credential_dir "$TLS_PENDING"
cleanup_credential_dir "$TLS_SEED"
cleanup_credential_dir "$TLS_FAILED"
if [ ! -d "$TLS" ] && credential_dir_complete "$TLS_PREVIOUS"; then
    mv "$TLS_PREVIOUS" "$TLS"
fi

if [ -f "$CREDENTIAL_PENDING" ]; then
    pending_generation=$(cat "$CREDENTIAL_PENDING" 2>/dev/null || true)
    pending_phase=$(cat "$CREDENTIAL_PENDING_PHASE" 2>/dev/null || true)
    case "$pending_phase" in
        switching|active)
            if credential_dir_complete "$TLS" &&
                    credential_dir_complete "$TLS_PREVIOUS" &&
                    [ "$(cat "$TLS/generation")" = "$pending_generation" ]; then
                mv "$TLS" "$TLS_FAILED"
                mv "$TLS_PREVIOUS" "$TLS"
                cleanup_credential_dir "$TLS_FAILED"
            fi
            ;;
        prepared) ;;
        *)
            echo "membridge product: invalid credential transaction phase" >"$LOG"
            exit 1
            ;;
    esac
    if [ -f "$CREDENTIAL_PENDING_REVOKED" ]; then
        printf '%s\n' revoked >"$CREDENTIAL_REVOKED"
        chown 0:0 "$CREDENTIAL_REVOKED"
        chmod 0600 "$CREDENTIAL_REVOKED"
        chcon u:object_r:vendor_membridge_data_file:s0 "$CREDENTIAL_REVOKED"
    fi
    rm -f "$CREDENTIAL_PENDING" "$CREDENTIAL_PENDING_PHASE" \
        "$CREDENTIAL_PENDING_REVOKED"
fi

if ! credential_dir_complete "$TLS"; then
    [ -d "$MODDIR/device" ] || {
        printf '%s\n' 'membridge product: no existing TLS credentials and no packaged device seed; install requires an existing MemBridge credential generation' >"$LOG"
        chown 0:0 "$LOG"
        chmod 0600 "$LOG"
        chcon u:object_r:vendor_membridge_data_file:s0 "$LOG"
        exit 1
    }
    mkdir "$TLS_SEED"
    for name in ca-cert.pem client-allowlist.txt membridge.token server-cert.pem \
            server-key.pem; do
        copy_private "$MODDIR/device/$name" "$TLS_SEED/$name"
    done
    printf '%s\n' packaged >"$TLS_SEED/generation"
    label_credential_dir "$TLS_SEED"
    "$BIN/membridge_tls_proxy" --check-credentials \
        --client-ca "$TLS_SEED/ca-cert.pem" \
        --cert "$TLS_SEED/server-cert.pem" \
        --key "$TLS_SEED/server-key.pem" \
        --client-allowlist "$TLS_SEED/client-allowlist.txt" || {
        cleanup_credential_dir "$TLS_SEED"
        echo "membridge product: packaged credentials are invalid" >"$LOG"
        exit 1
    }
    cleanup_credential_dir "$TLS"
    mv "$TLS_SEED" "$TLS"
fi

label_credential_dir "$TLS"
rm -f "$DATA/membridge.token"

[ -c /dev/mem_rw ] || {
    echo "membridge product: /dev/mem_rw is missing" >"$LOG"
    exit 1
}
chcon u:object_r:vendor_membridge_device:s0 /dev/mem_rw




found=
for sysdev in /sys/class/misc/zx????; do
    [ -r "$sysdev/dev" ] || continue
    name=${sysdev##*/}
    case "$name" in
        zx[a-z][a-z][a-z][a-z]) ;;
        *) continue ;;
    esac
    [ "$(cat "$sysdev/dev")" != "" ] || continue
    node="/dev/$name"
    [ -c "$node" ] || continue
    major_hex=$(stat -c %t "$node")
    [ "$major_hex" = a ] || continue
    [ -z "$found" ] || {
        echo "membridge product: ambiguous HWBP nodes" >"$LOG"
        exit 1
    }
    found=$node
done

[ -n "$found" ] || {
    echo "membridge product: HWBP node is missing" >"$LOG"
    exit 1
}
chown 0:0 "$found"
chmod 0600 "$found"
chcon u:object_r:vendor_hwbp_device:s0 "$found"
printf '%s\n' "${found##*/}" >"$DATA/hwbp.node"
chown 0:0 "$DATA/hwbp.node"
chmod 0600 "$DATA/hwbp.node"
chcon u:object_r:vendor_membridge_data_file:s0 "$DATA/hwbp.node"

printf '%s\n' "membridge product: labels and credentials ready" >"$LOG"
chown 0:0 "$LOG"
chmod 0600 "$LOG"
chcon u:object_r:vendor_membridge_data_file:s0 "$LOG"
touch "$DATA/install.ready"
chown 0:0 "$DATA/install.ready"
chmod 0600 "$DATA/install.ready"
chcon u:object_r:vendor_membridge_data_file:s0 "$DATA/install.ready"
