#!/system/bin/sh

setprop ctl.stop vendor.membridge_softap_setup
setprop ctl.stop vendor.membridge_softap_teardown
setprop ctl.stop vendor.membridge_softap_watchdog
setprop ctl.stop vendor.membridge_lan_setup
setprop ctl.stop vendor.membridge_lan_teardown
setprop ctl.stop vendor.membridge_lan_watchdog
setprop ctl.stop vendor.membridge_tls_proxy_softap
setprop ctl.stop vendor.membridge_tls_proxy
setprop ctl.stop vendor.membridge_worker

# Remove project-owned SoftAP/LAN firewall chains idempotently; unrelated
# Android networking rules are never touched here.
for chain in MBRIDGE_SAP_IN MBRIDGE_SAP_OUT MBRIDGE_LAN_IN MBRIDGE_LAN_OUT; do
    hook=INPUT
    [ "$chain" = MBRIDGE_SAP_OUT ] && hook=OUTPUT
    iptables -w -S "$hook" 2>/dev/null | grep -- "-j $chain\$" |
        while IFS= read -r rule; do
            iptables -w ${rule/-A/-D} 2>/dev/null || true
        done
    iptables -w -F "$chain" 2>/dev/null || true
    iptables -w -X "$chain" 2>/dev/null || true
done

DATA=/data/vendor/membridge
