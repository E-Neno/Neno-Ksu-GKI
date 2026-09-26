#!/system/bin/sh

ui_print "- Checking MemBridge product prerequisites"
[ "$ARCH" = arm64 ] || abort "! arm64 device required"
[ "$API" -ge 35 ] || abort "! Android API 35 or newer required"

set_perm "$MODPATH/post-fs-data.sh" 0 0 0755
set_perm "$MODPATH/service.sh" 0 0 0755
set_perm "$MODPATH/action.sh" 0 0 0755
set_perm "$MODPATH/uninstall.sh" 0 0 0755
set_perm_recursive "$MODPATH/initrc" 0 0 0755 0644
set_perm_recursive "$MODPATH/device" 0 0 0700 0600
set_perm_recursive "$MODPATH/system/vendor/bin" 0 2000 0755 0755

ui_print "- Module is fail-closed until the combined kernel is booted"
ui_print "- Reboot after flashing the matching product boot image"
