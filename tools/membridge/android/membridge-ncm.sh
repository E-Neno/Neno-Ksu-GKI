#!/system/bin/sh
# Manual NCM bring-up only. This is not an init/SELinux production service.

set -eu

CONFIG_FILE=${MEMBRIDGE_NCM_CONFIG:-}

: "${NCM_INTERFACE:=usb0}"
: "${NCM_DEVICE_IP:=192.168.42.1}"
: "${NCM_PEER_IP:=192.168.42.2}"
: "${NCM_PREFIX_LENGTH:=30}"
: "${NCM_USB_FUNCTIONS:=ncm,adb}"
: "${NCM_PORT:=27443}"
: "${MEMBRIDGE_TRUSTED_DIR:=/data/adb/membridge}"
: "${MEMBRIDGE_RUNTIME_DIR:=$MEMBRIDGE_TRUSTED_DIR/runtime}"
: "${MEMBRIDGE_PKI_DIR:=$MEMBRIDGE_TRUSTED_DIR/pki}"
: "${MEMBRIDGE_TOKEN_FILE:=$MEMBRIDGE_PKI_DIR/membridge.token}"
: "${MEMBRIDGE_DAEMON:=$MEMBRIDGE_TRUSTED_DIR/membridge_daemon}"
: "${MEMBRIDGE_PROXY:=$MEMBRIDGE_TRUSTED_DIR/membridge_tls_proxy}"
: "${MEMBRIDGE_GATEWAY_UID:=9999}"
: "${MEMBRIDGE_ALLOW_SHARED_UID_TEST:=0}"

DAEMON_PID_FILE=
PROXY_PID_FILE=
DAEMON_LOG=
PROXY_LOG=
SOCKET_PATH=
ROLLBACK_ACTIVE=0
USB_SWITCHED=0

FW_INPUT=MBRIDGE_NCM_IN
FW_OUTPUT=MBRIDGE_NCM_OUT

die() {
    echo "membridge-ncm: $*" >&2
    exit 1
}

usage() {
    cat >&2 <<'EOF'
Usage: membridge-ncm.sh up --confirm-usb-switch
       membridge-ncm.sh down [--restore-adb]

MEMBRIDGE_NCM_CONFIG may name a root-owned 0400/0600 key=value file.
The up action is disabled in this revision. Its implementation remains for
review, but it cannot run until the v2 and platform security boundaries exist.
EOF
    exit 2
}

require_root() {
    [ "$(id -u)" = 0 ] || die "must run as root"
}

require_command() {
    command -v "$1" >/dev/null 2>&1 || die "missing command: $1"
}

root_file_metadata() {
    file=$1
    [ -f "$file" ] && [ ! -L "$file" ] || die "not a regular root file: $file"
    owner=$(stat -c %u "$file") || die "cannot inspect owner: $file"
    mode=$(stat -c %a "$file") || die "cannot inspect mode: $file"
    [ "$owner" = 0 ] || die "file must be owned by root: $file"
    case "$mode" in
        *[2367][0-9]|*[0-9][2367]) die "file is writable by group/other: $file" ;;
    esac
    ROOT_FILE_MODE=$mode
}

root_directory_metadata() {
    directory=$1
    [ -d "$directory" ] && [ ! -L "$directory" ] ||
        die "not a regular root directory: $directory"
    owner=$(stat -c %u "$directory") || die "cannot inspect owner: $directory"
    mode=$(stat -c %a "$directory") || die "cannot inspect mode: $directory"
    [ "$owner" = 0 ] || die "directory must be owned by root: $directory"
    case "$mode" in
        *[2367][0-9]|*[0-9][2367]) die "directory is writable by group/other: $directory" ;;
    esac
}

load_config() {
    [ -n "$CONFIG_FILE" ] || return 0
    root_file_metadata "$CONFIG_FILE"
    case "$ROOT_FILE_MODE" in
        *00) ;;
        *) die "config must deny all group/other access: $CONFIG_FILE" ;;
    esac

    while IFS= read -r line || [ -n "$line" ]; do
        case "$line" in
            ''|'#'*) continue ;;
            *=*) ;;
            *) die "invalid config line" ;;
        esac
        key=${line%%=*}
        value=${line#*=}
        case "$value" in
            ''|*[!A-Za-z0-9_.,:/=-]*) die "unsafe value for $key" ;;
        esac
        case "$key" in
            NCM_INTERFACE) NCM_INTERFACE=$value ;;
            NCM_DEVICE_IP) NCM_DEVICE_IP=$value ;;
            NCM_PEER_IP) NCM_PEER_IP=$value ;;
            NCM_PREFIX_LENGTH) NCM_PREFIX_LENGTH=$value ;;
            NCM_USB_FUNCTIONS) NCM_USB_FUNCTIONS=$value ;;
            NCM_PORT) NCM_PORT=$value ;;
            MEMBRIDGE_RUNTIME_DIR) MEMBRIDGE_RUNTIME_DIR=$value ;;
            MEMBRIDGE_TRUSTED_DIR) MEMBRIDGE_TRUSTED_DIR=$value ;;
            MEMBRIDGE_PKI_DIR) MEMBRIDGE_PKI_DIR=$value ;;
            MEMBRIDGE_TOKEN_FILE) MEMBRIDGE_TOKEN_FILE=$value ;;
            MEMBRIDGE_DAEMON) MEMBRIDGE_DAEMON=$value ;;
            MEMBRIDGE_PROXY) MEMBRIDGE_PROXY=$value ;;
            MEMBRIDGE_GATEWAY_UID) MEMBRIDGE_GATEWAY_UID=$value ;;
            MEMBRIDGE_ALLOW_SHARED_UID_TEST) MEMBRIDGE_ALLOW_SHARED_UID_TEST=$value ;;
            *) die "unknown config key: $key" ;;
        esac
    done <"$CONFIG_FILE"
}

validate_path() {
    value=$1
    case "$value" in
        /*) ;;
        *) die "path must be absolute: $value" ;;
    esac
    case "$value" in
        */../*|*/..|*/./*|*/.|*//*) die "path must be normalized: $value" ;;
    esac
    case "$value" in
        "$MEMBRIDGE_TRUSTED_DIR"|"$MEMBRIDGE_TRUSTED_DIR"/*) ;;
        *) die "path must stay inside MEMBRIDGE_TRUSTED_DIR: $value" ;;
    esac
}

validate_config() {
	[ "$MEMBRIDGE_TRUSTED_DIR" = "/data/adb/membridge" ] ||
		die "manual profile uses a fixed trusted directory"
    case "$NCM_INTERFACE" in
        ''|*[!A-Za-z0-9_.-]*) die "invalid NCM_INTERFACE: $NCM_INTERFACE" ;;
    esac
    [ "${#NCM_INTERFACE}" -le 15 ] || die "NCM_INTERFACE is too long"
    case "$NCM_DEVICE_IP:$NCM_PEER_IP" in
        ''|*[!0-9.:]*) die "NCM device and peer addresses must be numeric IPv4" ;;
    esac
    [ "$NCM_DEVICE_IP" != "$NCM_PEER_IP" ] || die "device and peer IP must differ"
    case "$NCM_DEVICE_IP:$NCM_PEER_IP" in
        0.*|127.*|224.*|255.*|*:0.*|*:127.*|*:224.*|*:255.*)
            die "NCM addresses are not usable private addresses" ;;
    esac
    case "$NCM_PREFIX_LENGTH" in
        ''|*[!0-9]*) die "invalid NCM_PREFIX_LENGTH" ;;
    esac
    [ "$NCM_PREFIX_LENGTH" -ge 1 ] && [ "$NCM_PREFIX_LENGTH" -le 30 ] ||
        die "NCM_PREFIX_LENGTH must be between 1 and 30"
    case "$NCM_PORT" in
        ''|*[!0-9]*) die "invalid NCM_PORT" ;;
    esac
    [ "$NCM_PORT" -ge 1 ] && [ "$NCM_PORT" -le 65535 ] || die "invalid NCM_PORT"
    [ "$NCM_USB_FUNCTIONS" = "ncm,adb" ] || die "manual profile only permits ncm,adb"
    case "$MEMBRIDGE_GATEWAY_UID" in
        ''|*[!0-9]*) die "invalid MEMBRIDGE_GATEWAY_UID" ;;
    esac
    [ "$MEMBRIDGE_GATEWAY_UID" -gt 0 ] || die "gateway UID must be positive"
    case "$MEMBRIDGE_ALLOW_SHARED_UID_TEST" in
        0|1) ;;
        *) die "MEMBRIDGE_ALLOW_SHARED_UID_TEST must be 0 or 1" ;;
    esac
    if [ "$MEMBRIDGE_GATEWAY_UID" = 9999 ] &&
        [ "$MEMBRIDGE_ALLOW_SHARED_UID_TEST" != 1 ]; then
        die "UID 9999 is shared; temporary use requires MEMBRIDGE_ALLOW_SHARED_UID_TEST=1"
    fi

    validate_path "$MEMBRIDGE_TRUSTED_DIR"
    root_directory_metadata "$MEMBRIDGE_TRUSTED_DIR"
    for path in "$MEMBRIDGE_RUNTIME_DIR" "$MEMBRIDGE_PKI_DIR" \
        "$MEMBRIDGE_TOKEN_FILE" "$MEMBRIDGE_DAEMON" "$MEMBRIDGE_PROXY"; do
        validate_path "$path"
    done

    root_directory_metadata "$MEMBRIDGE_PKI_DIR"
    root_file_metadata "$MEMBRIDGE_DAEMON"
    [ -x "$MEMBRIDGE_DAEMON" ] || die "daemon is not executable"
    root_file_metadata "$MEMBRIDGE_PROXY"
    [ -x "$MEMBRIDGE_PROXY" ] || die "proxy is not executable"
    root_file_metadata "$MEMBRIDGE_PKI_DIR/ca-cert.pem"
    root_file_metadata "$MEMBRIDGE_PKI_DIR/server-cert.pem"
    root_file_metadata "$MEMBRIDGE_PKI_DIR/server-key.pem"
    case "$ROOT_FILE_MODE" in
        *00) ;;
        *) die "server key must deny all group/other access" ;;
    esac
    root_file_metadata "$MEMBRIDGE_TOKEN_FILE"
    case "$ROOT_FILE_MODE" in
        *00) ;;
        *) die "token must deny all group/other access" ;;
    esac
    token_size=$(stat -c %s "$MEMBRIDGE_TOKEN_FILE") || die "cannot inspect token size"
    [ "$token_size" = 32 ] || die "token must already exist and contain exactly 32 bytes"
}

validate_stop_config() {
	[ "$MEMBRIDGE_TRUSTED_DIR" = "/data/adb/membridge" ] ||
		die "manual profile uses a fixed trusted directory"
    case "$NCM_INTERFACE" in
        ''|*[!A-Za-z0-9_.-]*) die "invalid NCM_INTERFACE: $NCM_INTERFACE" ;;
    esac
    [ "${#NCM_INTERFACE}" -le 15 ] || die "NCM_INTERFACE is too long"
    case "$NCM_DEVICE_IP:$NCM_PEER_IP" in
        ''|*[!0-9.:]*) die "invalid NCM addresses" ;;
    esac
    case "$NCM_PREFIX_LENGTH" in
        ''|*[!0-9]*) die "invalid NCM_PREFIX_LENGTH" ;;
    esac
    validate_path "$MEMBRIDGE_TRUSTED_DIR"
    root_directory_metadata "$MEMBRIDGE_TRUSTED_DIR"
    for path in "$MEMBRIDGE_RUNTIME_DIR" "$MEMBRIDGE_DAEMON" "$MEMBRIDGE_PROXY"; do
        validate_path "$path"
    done
}

set_runtime_paths() {
    DAEMON_PID_FILE="$MEMBRIDGE_RUNTIME_DIR/daemon.pid"
    PROXY_PID_FILE="$MEMBRIDGE_RUNTIME_DIR/proxy.pid"
    DAEMON_LOG="$MEMBRIDGE_RUNTIME_DIR/daemon.log"
    PROXY_LOG="$MEMBRIDGE_RUNTIME_DIR/proxy.log"
    SOCKET_PATH="$MEMBRIDGE_RUNTIME_DIR/control.sock"
}

process_matches() {
    pid=$1
    executable=$2
    case "$pid" in
        ''|*[!0-9]*) return 1 ;;
    esac
    [ -r "/proc/$pid/cmdline" ] || return 1
    command_line=$(tr '\000' ' ' <"/proc/$pid/cmdline" 2>/dev/null || true)
    case "$command_line" in
        "$executable"|"$executable "*) return 0 ;;
        *) return 1 ;;
    esac
}

prepare_runtime() {
    [ ! -L "$MEMBRIDGE_RUNTIME_DIR" ] || die "runtime directory must not be a symlink"
    mkdir -p "$MEMBRIDGE_RUNTIME_DIR"
    owner=$(stat -c %u "$MEMBRIDGE_RUNTIME_DIR") || die "cannot inspect runtime directory"
    mode=$(stat -c %a "$MEMBRIDGE_RUNTIME_DIR") || die "cannot inspect runtime directory"
    [ "$owner" = 0 ] || die "runtime directory must be root-owned"
    case "$mode" in
        *[2367][0-9]|*[0-9][2367]) die "runtime directory is writable by group/other" ;;
    esac
    chmod 0711 "$MEMBRIDGE_RUNTIME_DIR"

    for entry in "$DAEMON_PID_FILE:$MEMBRIDGE_DAEMON" "$PROXY_PID_FILE:$MEMBRIDGE_PROXY"; do
        pid_file=${entry%%:*}
        executable=${entry#*:}
        if [ -r "$pid_file" ]; then
            pid=$(cat "$pid_file" 2>/dev/null || true)
            case "$pid" in
                ''|*[!0-9]*) ;;
                *)
                    if [ -d "/proc/$pid" ]; then
                        process_matches "$pid" "$executable" ||
                            die "PID file points to an unexpected process: $pid_file"
                        die "MemBridge is already running"
                    fi
                    ;;
            esac
            rm -f "$pid_file"
        fi
    done
    [ ! -e "$SOCKET_PATH" ] || die "control socket already exists: $SOCKET_PATH"
    rm -f "$DAEMON_LOG" "$PROXY_LOG"
}

wait_for_interface() {
    n=0
    while [ "$n" -lt 40 ]; do
        ip link show dev "$NCM_INTERFACE" >/dev/null 2>&1 && return 0
        n=$((n + 1))
        sleep 0.25
    done
    return 1
}

wait_for_daemon_ready() {
    n=0
    while [ "$n" -lt 40 ]; do
        pid=$(cat "$DAEMON_PID_FILE" 2>/dev/null || true)
        process_matches "$pid" "$MEMBRIDGE_DAEMON" || return 1
        if [ -S "$SOCKET_PATH" ] &&
            grep -F "membridge: root worker ready" "$DAEMON_LOG" >/dev/null 2>&1; then
            return 0
        fi
        n=$((n + 1))
        sleep 0.25
    done
    return 1
}

require_free_tls_port() {
    if ss -H -ltn | grep -E ":${NCM_PORT}[[:space:]]" >/dev/null 2>&1; then
        die "TCP port is already in use: $NCM_PORT"
    fi
}

stop_pid_file() {
    pid_file=$1
    executable=$2
    [ -r "$pid_file" ] || return 0
    pid=$(cat "$pid_file" 2>/dev/null || true)
    case "$pid" in
        ''|*[!0-9]*) rm -f "$pid_file"; return 0 ;;
    esac
    if ! process_matches "$pid" "$executable"; then
        if [ -d "/proc/$pid" ]; then
            echo "membridge-ncm: refusing to signal unexpected process: $pid_file" >&2
            return 1
        fi
        rm -f "$pid_file"
        return 0
    fi
    kill -TERM "$pid" 2>/dev/null || true
    n=0
    while process_matches "$pid" "$executable" && [ "$n" -lt 20 ]; do
        n=$((n + 1))
        sleep 0.1
    done
    process_matches "$pid" "$executable" && kill -KILL "$pid" 2>/dev/null || true
    rm -f "$pid_file"
}

remove_firewall() {
    while iptables -w -D INPUT -i "$NCM_INTERFACE" -j "$FW_INPUT" 2>/dev/null; do :; done
    iptables -w -C INPUT -i "$NCM_INTERFACE" -j "$FW_INPUT" 2>/dev/null && return 1
    while iptables -w -D OUTPUT -o "$NCM_INTERFACE" -j "$FW_OUTPUT" 2>/dev/null; do :; done
    iptables -w -C OUTPUT -o "$NCM_INTERFACE" -j "$FW_OUTPUT" 2>/dev/null && return 1
    while iptables -w -D FORWARD -i "$NCM_INTERFACE" -j DROP 2>/dev/null; do :; done
    iptables -w -C FORWARD -i "$NCM_INTERFACE" -j DROP 2>/dev/null && return 1
    while iptables -w -D FORWARD -o "$NCM_INTERFACE" -j DROP 2>/dev/null; do :; done
    iptables -w -C FORWARD -o "$NCM_INTERFACE" -j DROP 2>/dev/null && return 1
    while ip6tables -w -D INPUT -i "$NCM_INTERFACE" -j DROP 2>/dev/null; do :; done
    ip6tables -w -C INPUT -i "$NCM_INTERFACE" -j DROP 2>/dev/null && return 1
    while ip6tables -w -D OUTPUT -o "$NCM_INTERFACE" -j DROP 2>/dev/null; do :; done
    ip6tables -w -C OUTPUT -o "$NCM_INTERFACE" -j DROP 2>/dev/null && return 1
    while ip6tables -w -D FORWARD -i "$NCM_INTERFACE" -j DROP 2>/dev/null; do :; done
    ip6tables -w -C FORWARD -i "$NCM_INTERFACE" -j DROP 2>/dev/null && return 1
    while ip6tables -w -D FORWARD -o "$NCM_INTERFACE" -j DROP 2>/dev/null; do :; done
    ip6tables -w -C FORWARD -o "$NCM_INTERFACE" -j DROP 2>/dev/null && return 1
    iptables -w -F "$FW_INPUT" 2>/dev/null || return 1
    iptables -w -X "$FW_INPUT" 2>/dev/null || return 1
    iptables -w -F "$FW_OUTPUT" 2>/dev/null || return 1
    iptables -w -X "$FW_OUTPUT" 2>/dev/null || return 1
    if iptables -w -nL "$FW_INPUT" >/dev/null 2>&1 ||
        iptables -w -nL "$FW_OUTPUT" >/dev/null 2>&1; then
        return 1
    fi
    if ip6tables -w -C INPUT -i "$NCM_INTERFACE" -j DROP 2>/dev/null ||
        ip6tables -w -C OUTPUT -o "$NCM_INTERFACE" -j DROP 2>/dev/null ||
        ip6tables -w -C FORWARD -i "$NCM_INTERFACE" -j DROP 2>/dev/null ||
        ip6tables -w -C FORWARD -o "$NCM_INTERFACE" -j DROP 2>/dev/null; then
        return 1
    fi
    return 0
}

install_firewall() {
    iptables -w -N "$FW_INPUT"
    iptables -w -A "$FW_INPUT" -s "$NCM_PEER_IP" -d "$NCM_DEVICE_IP" \
        -p tcp --dport "$NCM_PORT" -m conntrack --ctstate NEW,ESTABLISHED -j ACCEPT
    iptables -w -A "$FW_INPUT" -j DROP
    iptables -w -N "$FW_OUTPUT"
    iptables -w -A "$FW_OUTPUT" -s "$NCM_DEVICE_IP" -d "$NCM_PEER_IP" \
        -p tcp --sport "$NCM_PORT" -m conntrack --ctstate ESTABLISHED -j ACCEPT
    iptables -w -A "$FW_OUTPUT" -j DROP
    iptables -w -I INPUT 1 -i "$NCM_INTERFACE" -j "$FW_INPUT"
    iptables -w -I OUTPUT 1 -o "$NCM_INTERFACE" -j "$FW_OUTPUT"
    iptables -w -I FORWARD 1 -i "$NCM_INTERFACE" -j DROP
    iptables -w -I FORWARD 1 -o "$NCM_INTERFACE" -j DROP
    ip6tables -w -I INPUT 1 -i "$NCM_INTERFACE" -j DROP
    ip6tables -w -I OUTPUT 1 -o "$NCM_INTERFACE" -j DROP
    ip6tables -w -I FORWARD 1 -i "$NCM_INTERFACE" -j DROP
    ip6tables -w -I FORWARD 1 -o "$NCM_INTERFACE" -j DROP
}

assert_firewall_active() {
    iptables -w -C INPUT -i "$NCM_INTERFACE" -j "$FW_INPUT"
    iptables -w -C OUTPUT -o "$NCM_INTERFACE" -j "$FW_OUTPUT"
    iptables -w -C FORWARD -i "$NCM_INTERFACE" -j DROP
    iptables -w -C FORWARD -o "$NCM_INTERFACE" -j DROP
    ip6tables -w -C INPUT -i "$NCM_INTERFACE" -j DROP
    ip6tables -w -C OUTPUT -o "$NCM_INTERFACE" -j DROP
    ip6tables -w -C FORWARD -i "$NCM_INTERFACE" -j DROP
    ip6tables -w -C FORWARD -o "$NCM_INTERFACE" -j DROP
    iptables -w -C "$FW_INPUT" -s "$NCM_PEER_IP" -d "$NCM_DEVICE_IP" \
        -p tcp --dport "$NCM_PORT" -m conntrack --ctstate NEW,ESTABLISHED -j ACCEPT
    iptables -w -C "$FW_INPUT" -j DROP
    iptables -w -C "$FW_OUTPUT" -s "$NCM_DEVICE_IP" -d "$NCM_PEER_IP" \
        -p tcp --sport "$NCM_PORT" -m conntrack --ctstate ESTABLISHED -j ACCEPT
    iptables -w -C "$FW_OUTPUT" -j DROP
}

assert_firewall_absent() {
    iptables -w -nL "$FW_INPUT" >/dev/null 2>&1 &&
        die "firewall chain already exists: $FW_INPUT; run down first"
    iptables -w -nL "$FW_OUTPUT" >/dev/null 2>&1 &&
        die "firewall chain already exists: $FW_OUTPUT; run down first"
}

rollback() {
    status=$?
    trap - EXIT HUP INT TERM
    if [ "$ROLLBACK_ACTIVE" = 1 ]; then
        cleanup_ok=1
        stop_pid_file "$PROXY_PID_FILE" "$MEMBRIDGE_PROXY" || cleanup_ok=0
        stop_pid_file "$DAEMON_PID_FILE" "$MEMBRIDGE_DAEMON" || cleanup_ok=0
        if [ "$USB_SWITCHED" != 0 ]; then
            svc usb setFunctions adb >/dev/null 2>&1 || cleanup_ok=0
        fi
        if ip link show dev "$NCM_INTERFACE" >/dev/null 2>&1; then
            ip -4 addr del "$NCM_DEVICE_IP/$NCM_PREFIX_LENGTH" \
                dev "$NCM_INTERFACE" 2>/dev/null || cleanup_ok=0
        fi
        if [ "$cleanup_ok" = 1 ]; then
            remove_firewall || cleanup_ok=0
        fi
        rm -f "$SOCKET_PATH"
        if [ "$cleanup_ok" != 1 ]; then
            echo "membridge-ncm: rollback kept firewall rules; manual cleanup is required" >&2
        fi
    fi
    [ "$status" -ne 0 ] || status=1
    exit "$status"
}

up() {
    [ "$#" -eq 1 ] && [ "${1:-}" = "--confirm-usb-switch" ] ||
        die "up requires --confirm-usb-switch"
    die "up is disabled until v2 worker/gateway, TLS proxy domain, and a tested session-gate kernel are integrated"
    validate_config
    set_runtime_paths
    SHARED_UID_FLAG=
    [ "$MEMBRIDGE_ALLOW_SHARED_UID_TEST" = 1 ] && SHARED_UID_FLAG=--allow-shared-uid-test
    prepare_runtime
    require_free_tls_port
    assert_firewall_absent
    ROLLBACK_ACTIVE=1
    trap rollback EXIT HUP INT TERM
    install_firewall

    USB_SWITCHED=1
    svc usb setFunctions "$NCM_USB_FUNCTIONS"
    wait_for_interface || die "USB NCM interface did not appear: $NCM_INTERFACE"
    if [ -w "/proc/sys/net/ipv6/conf/$NCM_INTERFACE/disable_ipv6" ]; then
        echo 1 >"/proc/sys/net/ipv6/conf/$NCM_INTERFACE/disable_ipv6"
    fi
    ip link set dev "$NCM_INTERFACE" up
    ip -4 addr replace "$NCM_DEVICE_IP/$NCM_PREFIX_LENGTH" dev "$NCM_INTERFACE"
    ip -4 addr show dev "$NCM_INTERFACE" | grep -F "inet $NCM_DEVICE_IP/$NCM_PREFIX_LENGTH " >/dev/null ||
        die "NCM address was not installed on $NCM_INTERFACE"
    assert_firewall_active || die "NCM firewall rules were changed or removed"

    "$MEMBRIDGE_DAEMON" \
        --unix-socket "$SOCKET_PATH" \
        --proxy-uid "$MEMBRIDGE_GATEWAY_UID" \
        --gateway-uid "$MEMBRIDGE_GATEWAY_UID" \
        --token-file "$MEMBRIDGE_TOKEN_FILE" \
        --require-token-file \
        --require-session-gate >"$DAEMON_LOG" 2>&1 &
    echo $! >"$DAEMON_PID_FILE"
    wait_for_daemon_ready || die "daemon did not reach its final ready state"
    require_free_tls_port

    "$MEMBRIDGE_PROXY" \
        --listen "$NCM_DEVICE_IP:$NCM_PORT" \
        --interface "$NCM_INTERFACE" \
        --allow-ncm-listen \
        --peer-ip "$NCM_PEER_IP" \
        $SHARED_UID_FLAG \
        --upstream "unix:$SOCKET_PATH" \
        --client-ca "$MEMBRIDGE_PKI_DIR/ca-cert.pem" \
        --cert "$MEMBRIDGE_PKI_DIR/server-cert.pem" \
        --key "$MEMBRIDGE_PKI_DIR/server-key.pem" \
        --gateway-uid "$MEMBRIDGE_GATEWAY_UID" >"$PROXY_LOG" 2>&1 &
    echo $! >"$PROXY_PID_FILE"
    sleep 1
    process_matches "$(cat "$PROXY_PID_FILE")" "$MEMBRIDGE_PROXY" ||
        die "TLS proxy exited; inspect $PROXY_LOG"

    ROLLBACK_ACTIVE=0
    trap - EXIT HUP INT TERM
    echo "membridge-ncm: listening on $NCM_DEVICE_IP:$NCM_PORT via $NCM_INTERFACE"
    echo "membridge-ncm: configure the Windows NCM adapter as $NCM_PEER_IP/$NCM_PREFIX_LENGTH"
}

down() {
    case "${1:-}" in
        ''|--restore-adb) ;;
        *) usage ;;
    esac
    validate_stop_config
    set_runtime_paths
    cleanup_ok=1
    stop_pid_file "$PROXY_PID_FILE" "$MEMBRIDGE_PROXY" || cleanup_ok=0
    stop_pid_file "$DAEMON_PID_FILE" "$MEMBRIDGE_DAEMON" || cleanup_ok=0
    if [ "${1:-}" = "--restore-adb" ]; then
        svc usb setFunctions adb || cleanup_ok=0
    fi
    if ip link show dev "$NCM_INTERFACE" >/dev/null 2>&1; then
        ip -4 addr del "$NCM_DEVICE_IP/$NCM_PREFIX_LENGTH" \
            dev "$NCM_INTERFACE" 2>/dev/null || cleanup_ok=0
    fi
    if [ -w "/proc/sys/net/ipv6/conf/$NCM_INTERFACE/disable_ipv6" ]; then
        echo 0 >"/proc/sys/net/ipv6/conf/$NCM_INTERFACE/disable_ipv6"
    fi
    if [ "$cleanup_ok" = 1 ]; then
        remove_firewall || cleanup_ok=0
    fi
    rm -f "$SOCKET_PATH"
    if [ "$cleanup_ok" != 1 ]; then
        echo "membridge-ncm: cleanup failed; DROP rules were kept" >&2
        return 1
    fi
    echo "membridge-ncm: stopped"
}

require_root
for command in stat tr ip iptables ip6tables svc sleep grep ss; do
    require_command "$command"
done
load_config

ACTION=${1:-}
shift || true
case "$ACTION" in
    up) up "${1:-}" ;;
    down) down "${1:-}" ;;
    *) usage ;;
esac
