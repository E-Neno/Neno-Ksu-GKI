$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$lifecycle = Join-Path $PSScriptRoot 'membridge-lifecycle.ps1'
$hostHelper = Join-Path $PSScriptRoot 'membridge-ncm-host.ps1'
$productCtl = Join-Path (Split-Path -Parent $PSScriptRoot) `
    'android\ksu-module\system\vendor\bin\membridge-productctl'
$moduleRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $productCtl)))
$moduleService = Join-Path $moduleRoot 'service.sh'
$moduleUninstall = Join-Path $moduleRoot 'uninstall.sh'
$moduleInitRc = Join-Path $moduleRoot 'initrc\membridge.rc'
$modulePostFs = Join-Path $moduleRoot 'post-fs-data.sh'
$modulePolicy = Join-Path $moduleRoot 'sepolicy.rule'
$membridgeRoot = Split-Path -Parent (Split-Path -Parent $moduleRoot)
$toolsRoot = Split-Path -Parent $membridgeRoot
$productBuild = Join-Path $membridgeRoot 'product\build-product.ps1'
$uhidDaemon = Join-Path $toolsRoot 'uhidbridge\android\uhid_daemon.c'

foreach ($path in @($lifecycle, $hostHelper)) {
    $tokens = $null
    $errors = $null
    [Management.Automation.Language.Parser]::ParseFile(
        $path,
        [ref]$tokens,
        [ref]$errors
    ) | Out-Null
    if ($errors.Count -ne 0) {
        throw "PowerShell parse failed for $path`: $($errors[0].Message)"
    }
}

$lifecycleSource = Get-Content -LiteralPath $lifecycle -Raw
$hostSource = Get-Content -LiteralPath $hostHelper -Raw
$productCtlSource = Get-Content -LiteralPath $productCtl -Raw
$moduleServiceSource = Get-Content -LiteralPath $moduleService -Raw
$moduleUninstallSource = Get-Content -LiteralPath $moduleUninstall -Raw
$moduleInitRcSource = Get-Content -LiteralPath $moduleInitRc -Raw
$modulePostFsSource = Get-Content -LiteralPath $modulePostFs -Raw
$modulePolicySource = Get-Content -LiteralPath $modulePolicy -Raw
$productBuildSource = Get-Content -LiteralPath $productBuild -Raw
$uhidDaemonSource = Get-Content -LiteralPath $uhidDaemon -Raw
foreach ($contract in @(
    "[string]`$Transport = 'ncm'",
    '[string]$CredentialDeviceId',
    'function Get-DeviceStorePath',
    "Assert-SafeIdentifier -Value `$DeviceSerial -Name 'ADB transport serial'",
    "Assert-SafeIdentifier -Value `$CredentialDeviceId -Name 'Credential device ID'",
    '$deviceStore = Get-DeviceStorePath',
    "'disconnect' { Invoke-Disconnect }",
    'membridge-productctl ncm-up --confirm-usb-switch',
    'membridge-productctl ncm-down-request --restore-adb',
    'function Get-DeviceNcmDiagnosticSummary',
    'membridge-productctl ncm-diagnostics',
    'NCM device diagnostic:',
    'NCM teardown did not reach usb=adb and ncm.state=stopped',
    'NCM recovery-required:',
    'function Write-NcmRecoveryRequired',
    'function Resolve-NcmRecoveryRequired',
    'ncm_recovery_required=',
    'Assert-NoMemBridgeAdbForward',
    'Test-MemBridgeInfoOutput -Text $text',
    '[Convert]::ToUInt64',
    "'--protocol-version', '2'",
    "'--source-address', '192.168.42.2'",
    'Select-EffectiveNetRouteEntries',
    'Get-NcmHostLiveStatus',
    'Test-NcmDataPlaneReady',
    'credential_state=',
    'ncm_data_plane=',
    "'shell', 'getprop', 'ro.product.device'",
    "'shell', 'getprop', 'ro.boot.slot_suffix'",
    "'shell', 'getenforce'",
    'intentional-adb-failure'
)) {
    if (-not $lifecycleSource.Contains($contract)) {
        throw "Lifecycle NCM contract is missing: $contract"
    }
}
foreach ($contract in @(
    'NCM_CONFIGFS_BACKUP=$DATA/ncm.configfs-before',
    'NCM_DIAGNOSTICS=$DATA/ncm.diagnostics',
    'NCM_TEARDOWN_SERVICE=vendor.membridge_ncm_teardown',
    'ncm_diagnostics_reset()',
    'ncm_diagnostics_phase()',
    'ncm_diagnostics_failure()',
    'wait_ncm_gadget_function()',
    'wait_ncm_usb_backend_ready()',
    'wait_ncm_proxy_ready()',
    'ncm_proxy_live()',
    'ncm_proxy_restart_eligible()',
    'restart_ncm_proxy()',
    'adb_usb_backend_live()',
    'usb_udc_configured()',
    'usb_udc_state()',
    'usb.udc_state',
    'ncm_usb_identity_ready()',
    'ncm_usb_backend_live()',
    'NCM_USB_VENDOR_ID=0x05c6',
    'NCM_USB_PRODUCT_ID=0x908c',
    'usb.id_vendor',
    'usb.id_product',
    'prepare_ncm_usb_backend()',
    'restore_ncm_usb_backend()',
    'setprop sys.usb.configfs 1',
    'setprop sys.usb.configfs 2',
    'wait_property sys.usb.state adb',
    'restore-failed',
    'ncm-down-request',
    'ncm_down_request()',
    'ncm-boot-reconcile',
    'ncm_boot_reconcile()',
    'ncm-diagnostics',
    'NCM_WATCHDOG_SERVICE=vendor.membridge_ncm_watchdog',
    'ncm_data_plane_live()',
    'configure_ncm_data_plane()',
    'ncm_reconcile()',
    'ncm_starting_fresh()',
    'prepare_ncm_host_commit()',
    'wait_ncm_host_commit()',
    'awaiting-host-commit',
    'host-commit-authenticated',
    'host-commit-timeout',
    'ncm_watchdog()'
)) {
    if (-not $productCtlSource.Contains($contract)) {
        throw "Device NCM backend contract is missing: $contract"
    }
}
$commitPrepareStart = $productCtlSource.IndexOf('prepare_ncm_host_commit()')
$commitWaitStart = $productCtlSource.IndexOf('wait_ncm_host_commit()')
if ($commitPrepareStart -lt 0 -or $commitWaitStart -le $commitPrepareStart) {
    throw 'Device NCM Host commit preparation boundaries are missing'
}
$commitPrepareSource = $productCtlSource.Substring(
    $commitPrepareStart,
    $commitWaitStart - $commitPrepareStart
)
if (-not $commitPrepareSource.Contains('chmod 0600 "$NCM_HOST_COMMIT"')) {
    throw 'Device NCM Host commit marker is not mode 0600'
}
if ($commitPrepareSource -match 'chown\s+2919(?::2919)?\s+') {
    throw 'Device NCM Host commit marker incorrectly depends on an Android chown to proxy UID 2919'
}
$applyStart = $productCtlSource.IndexOf('ncm_apply()')
$upStart = $productCtlSource.IndexOf('ncm_up()')
if ($applyStart -lt 0 -or $upStart -le $applyStart) {
    throw 'Device NCM apply boundaries are missing'
}
$applySource = $productCtlSource.Substring($applyStart, $upStart - $applyStart)
if ($applySource.IndexOf('prepare_ncm_usb_backend') -gt $applySource.IndexOf('detect_ncm_interface')) {
    throw 'Device NCM backend is prepared after interface discovery'
}
$prepareStart = $productCtlSource.IndexOf('prepare_ncm_usb_backend()')
$restoreStart = $productCtlSource.IndexOf('restore_ncm_usb_backend()')
if ($prepareStart -lt 0 -or $restoreStart -le $prepareStart) {
    throw 'Device NCM USB backend function boundaries are missing'
}
$prepareSource = $productCtlSource.Substring($prepareStart, $restoreStart - $prepareStart)
foreach ($contract in @(
        'preflight-usb-config',
        'configfs-switch-requested',
        'configfs-adb-settle',
        'expected-stable-adb',
        'usb-config-none-requested',
        'setprop sys.usb.config none',
        'wait_property sys.usb.state none',
        'wait_usb_gadget_detached',
        'usb-gadget-detach',
        'remove_gadget_config_links',
        'usb-config-link-cleanup',
        'usb.link-cleanup-confirmation empty',
        'usb-config-none-confirmed',
        'usb-config-requested',
        'ncm-backend-confirmation',
        'state-or-function-not-observed'
    )) {
    if (-not $prepareSource.Contains($contract)) {
        throw "Device NCM transition diagnostic phase is missing: $contract"
    }
}
$noneRequestOffset = $prepareSource.IndexOf('setprop sys.usb.config none')
$configfsRequestOffset = $prepareSource.IndexOf('setprop sys.usb.configfs 1')
$ncmRequestOffset = $prepareSource.IndexOf('setprop sys.usb.config ncm,adb')
if ($configfsRequestOffset -lt 0 -or $noneRequestOffset -le $configfsRequestOffset -or
    $ncmRequestOffset -le $noneRequestOffset) {
    throw 'Device NCM backend does not switch to configfs-1 before detaching ADB and requesting ncm,adb'
}
if ($productCtlSource.Contains('*/"$wanted"|"$wanted"') -or
    -not $productCtlSource.Contains('*/$wanted|$wanted')) {
    throw 'Device NCM gadget-function matcher does not use Android-shell pattern expansion'
}
if ([regex]::Matches($productCtlSource, '"\$config"/f\[0-9\]\*').Count -ne 3) {
    throw 'Device NCM gadget inspection and cleanup do not cover vendor configfs fN links'
}
$ncmBackendStart = $productCtlSource.IndexOf('wait_ncm_usb_backend_ready()')
if ($ncmBackendStart -lt 0 -or $ncmBackendStart -ge $prepareStart) {
    throw 'Device NCM USB backend readiness function boundaries are missing'
}
$ncmBackendSource = $productCtlSource.Substring($ncmBackendStart, $prepareStart - $ncmBackendStart)
if (-not $ncmBackendSource.Contains('getprop sys.usb.state)" = ncm,adb') -or
    $ncmBackendSource.IndexOf('usb_udc_configured') -lt 0 -or
    $ncmBackendSource.IndexOf('ncm_usb_identity_ready') -lt 0 -or
    $ncmBackendSource.IndexOf('ncm_gadget_has_function ncm.0') -lt 0 -or
    $prepareSource.IndexOf('wait_ncm_usb_backend_ready') -lt 0) {
    throw 'Device NCM backend readiness does not require function, state, UDC, and descriptor identity confirmation'
}
$adbSettleStart = $productCtlSource.IndexOf('wait_adb_configfs_backend_stable()')
$detachStart = $productCtlSource.IndexOf('wait_usb_gadget_detached()')
$cleanupStart = $productCtlSource.IndexOf('remove_gadget_config_links()')
if ($adbSettleStart -lt 0 -or $detachStart -le $adbSettleStart -or
    $cleanupStart -le $detachStart -or $cleanupStart -ge $prepareStart) {
    throw 'Device configfs settle, detach, and link-cleanup function boundaries are missing'
}
$detachSource = $productCtlSource.Substring($detachStart, $cleanupStart - $detachStart)
foreach ($contract in @(
        'getprop sys.usb.state)" = none',
        '! usb_udc_configured',
        'stable=$((stable + 1))',
        '[ "$stable" -ge 3 ]',
        'usb.detach-confirmation state-udc'
    )) {
    if (-not $detachSource.Contains($contract)) {
        throw "Device USB gadget detach gate is missing: $contract"
    }
}
$cleanupSource = $productCtlSource.Substring($cleanupStart, $prepareStart - $cleanupStart)
foreach ($contract in @(
        '"$config"/function*',
        '"$config"/f[0-9]*',
        '[ -L "$link" ] || return 1',
        'rm -f "$link" || return 1',
        'ncm_gadget_functions)" = none'
    )) {
    if (-not $cleanupSource.Contains($contract)) {
        throw "Device stale configfs link cleanup is missing: $contract"
    }
}
if ($cleanupSource -match 'functions/(ncm\.0|ffs\.adb)' -or
    $cleanupSource -match '\brm\s+-rf?\s+[^\r\n]*functions/') {
    throw 'Device stale-link cleanup can remove a USB function instance'
}
if ($prepareSource.IndexOf('wait_adb_configfs_backend_stable') -lt 0 -or
    $prepareSource.IndexOf('wait_adb_configfs_backend_stable') -gt $noneRequestOffset -or
    $prepareSource.IndexOf('wait_usb_gadget_detached') -lt $noneRequestOffset -or
    $prepareSource.IndexOf('remove_gadget_config_links') -lt
        $prepareSource.IndexOf('wait_usb_gadget_detached')) {
    throw 'Device does not settle ADB, detach UDC, then remove only stale config links in order'
}
$configureStart = $productCtlSource.IndexOf('configure_ncm_data_plane()')
$prepareStart = $productCtlSource.IndexOf('prepare_ncm_usb_backend()')
if ($configureStart -lt 0 -or $prepareStart -le $configureStart) {
    throw 'Device NCM data-plane function boundaries are missing'
}
$configureSource = $productCtlSource.Substring($configureStart, $prepareStart - $configureStart)
if ($configureSource.IndexOf('wait_ncm_proxy_ready') -lt 0 -or
    $configureSource -match 'adb_ncm|ADB_NCM|service\.adb\.tcp\.port|ctl\.restart adbd') {
    throw 'NCM data-plane setup still couples physical ADB to the NCM proxy lifecycle'
}
foreach ($contract in @(
        'data-plane-worker-requested',
        'data-plane-worker worker-not-running',
        'data-plane-carrier-wait',
        'data-plane-carrier carrier-not-ready',
        'data-plane-address-stabilize',
        'data-plane-address ipv4-not-stable',
        'data-plane-firewall-install',
        'data-plane-firewall install-failed',
        'data-plane-uhid-requested',
        'data-plane-uhid daemon-not-running',
        'data-plane-proxy-requested',
        'data-plane-proxy listener-or-service-not-ready',
        'data-plane-ready'
    )) {
    if (-not $configureSource.Contains($contract)) {
        throw "NCM data-plane diagnostic contract is missing: $contract"
    }
}
foreach ($forbidden in @(
        'ADB_NCM_PORT',
        'adb_ncm_',
        'MBRIDGE_ADB_NCM',
        'service.adb.tcp.port',
        'ctl.restart adbd'
    )) {
    if ($productCtlSource.Contains($forbidden)) {
        throw "NCM controller still contains removed ADB-over-NCM coupling: $forbidden"
    }
}
$bootReconcileStart = $productCtlSource.IndexOf('ncm_boot_reconcile()')
$watchdogStart = $productCtlSource.IndexOf('ncm_watchdog()')
if ($bootReconcileStart -lt 0 -or $watchdogStart -le $bootReconcileStart) {
    throw 'NCM boot reconcile boundaries are missing'
}
$bootReconcileSource = $productCtlSource.Substring($bootReconcileStart, $watchdogStart - $bootReconcileStart)
foreach ($contract in @(
        'boot-non-ncm-baseline',
        'write_runtime_file "$NCM_STATE" stopped'
    )) {
    if (-not $bootReconcileSource.Contains($contract)) {
        throw "NCM boot reconcile contract is missing: $contract"
    }
}
if (-not $moduleServiceSource.Contains('membridge-productctl" ncm-boot-reconcile')) {
    throw 'Module service does not reconcile stale NCM state at boot'
}
$watchdogStart = $productCtlSource.IndexOf('ncm_watchdog()')
$upStart = $productCtlSource.IndexOf('ncm_up()')
if ($watchdogStart -lt 0 -or $upStart -le $watchdogStart) {
    throw 'NCM watchdog boundaries are missing'
}
$startingFreshStart = $productCtlSource.IndexOf('ncm_starting_fresh()')
if ($startingFreshStart -lt 0 -or $watchdogStart -le $startingFreshStart) {
    throw 'NCM starting grace function boundaries are missing'
}
$startingFreshSource = $productCtlSource.Substring($startingFreshStart, $watchdogStart - $startingFreshStart)
$watchdogSource = $productCtlSource.Substring($watchdogStart, $upStart - $watchdogStart)
if (-not $startingFreshSource.Contains('stat -c %Y') -or
    -not $startingFreshSource.Contains('[ $((now - modified)) -lt 30 ]') -or
    $watchdogSource.IndexOf('ncm_starting_fresh') -lt 0 -or
    $watchdogSource.IndexOf('ncm_starting_fresh') -gt $watchdogSource.IndexOf('ncm_data_plane_live') -or
    -not $watchdogSource.Contains('service_state "$NCM_SETUP_SERVICE")" = running') -or
    -not $watchdogSource.Contains('if [ "$(service_state "$NCM_SETUP_SERVICE")" = running ] ||')) {
    throw 'NCM watchdog does not defer reconciliation during a fresh setup transaction'
}
if ($watchdogSource.IndexOf('ncm_proxy_restart_eligible') -lt 0 -or
    $watchdogSource.IndexOf('restart_ncm_proxy') -lt 0 -or
    $watchdogSource.IndexOf('ncm_proxy_restart_eligible') -gt
        $watchdogSource.IndexOf('ncm_reconcile')) {
    throw 'NCM watchdog does not repair a stopped proxy before full reconciliation'
}
if (-not $watchdogSource.Contains('watchdog.proxy-restart retry-pending') -or
    $watchdogSource.IndexOf('watchdog.proxy-restart retry-pending') -gt
        $watchdogSource.IndexOf('ncm_reconcile')) {
    throw 'NCM watchdog proxy failure still falls through to full reconciliation'
}
$proxyRestartStart = $productCtlSource.IndexOf('restart_ncm_proxy()')
$dataPlaneStart = $productCtlSource.IndexOf('ncm_data_plane_live()')
if ($proxyRestartStart -lt 0 -or $dataPlaneStart -le $proxyRestartStart) {
    throw 'NCM proxy restart boundaries are missing'
}
$proxyEligibilityStart = $productCtlSource.IndexOf('ncm_proxy_restart_eligible()')
if ($proxyEligibilityStart -lt 0 -or $proxyRestartStart -le $proxyEligibilityStart) {
    throw 'NCM proxy restart eligibility boundaries are missing'
}
$proxyEligibilitySource = $productCtlSource.Substring(
    $proxyEligibilityStart,
    $proxyRestartStart - $proxyEligibilityStart
)
if (-not $proxyEligibilitySource.Contains('detect_ncm_interface') -or
    $proxyEligibilitySource.Contains('ADB_NCM_STATE') -or
    $proxyEligibilitySource.Contains('adb_ncm_listener_live')) {
    throw 'NCM proxy-only recovery still depends on adbd state or cannot recover a retained interface'
}
$proxyRestartSource = $productCtlSource.Substring($proxyRestartStart, $dataPlaneStart - $proxyRestartStart)
if (-not $proxyRestartSource.Contains('watchdog-proxy-restart-requested') -or
    -not $proxyRestartSource.Contains('wait_ncm_proxy_ready') -or
    -not $proxyRestartSource.Contains('watchdog-proxy-restarted') -or
    $proxyRestartSource.Contains('start_adb_ncm')) {
    throw 'NCM proxy restart does not remain isolated from adbd'
}
if (-not $watchdogSource.Contains('watchdog.recovery proxy-only')) {
    throw 'NCM watchdog does not record proxy-only recovery'
}
if ($watchdogSource.Contains('reassert_ncm_usb_backend')) {
    throw 'NCM watchdog still resets the USB backend and can restart adbd'
}
if (-not $watchdogSource.Contains('watchdog.backend-identity retry-pending')) {
    throw 'NCM watchdog does not record deferred USB backend recovery'
}
$adbBackendStart = $productCtlSource.IndexOf('adb_usb_backend_live()')
$prepareStart = $productCtlSource.IndexOf('prepare_ncm_usb_backend()')
if ($adbBackendStart -lt 0 -or $prepareStart -le $adbBackendStart) {
    throw 'Device ADB backend health function boundaries are missing'
}
$adbBackendSource = $productCtlSource.Substring($adbBackendStart, $prepareStart - $adbBackendStart)
if ($adbBackendSource.IndexOf('usb_udc_configured && return 0') -lt 0 -or
    $adbBackendSource.IndexOf('usb_udc_configured && return 0') -gt
        $adbBackendSource.IndexOf('ncm_gadget_has_function ffs.adb')) {
    throw 'Device ADB backend health does not prioritize UDC configuration state'
}
$ncmLiveStart = $productCtlSource.IndexOf('ncm_usb_backend_live()')
$adbLiveStart = $productCtlSource.IndexOf('adb_usb_backend_live()')
if ($ncmLiveStart -lt 0 -or $adbLiveStart -le $ncmLiveStart) {
    throw 'Device NCM live-backend function boundaries are missing'
}
$ncmLiveSource = $productCtlSource.Substring($ncmLiveStart, $adbLiveStart - $ncmLiveStart)
if ($ncmLiveSource.IndexOf('ncm_gadget_has_function ncm.0') -lt 0) {
    throw 'Device NCM live-backend health accepts a descriptor without the NCM function'
}
$restoreSource = $productCtlSource.Substring($restoreStart, $applyStart - $restoreStart)
if (-not $restoreSource.Contains('gadget-ffs-adb') -or
    -not $restoreSource.Contains('restore.adb-confirmation') -or
    -not $restoreSource.Contains('restore-already-adb')) {
    throw 'Device NCM restore does not accept the ROM-specific existing ADB gadget proof'
}
$restoreConfigfsOffset = $restoreSource.IndexOf('setprop sys.usb.configfs 2')
$restoreNoneOffset = $restoreSource.IndexOf('setprop sys.usb.config none')
$restoreDetachOffset = $restoreSource.IndexOf('wait_usb_gadget_detached')
$restoreCleanupOffset = $restoreSource.IndexOf('remove_gadget_config_links')
$restoreAdbOffset = $restoreSource.IndexOf('setprop sys.usb.config adb')
$restoreBindingOffset = $restoreSource.IndexOf('if wait_property sys.usb.state adb')
if ($restoreNoneOffset -lt 0 -or $restoreDetachOffset -le $restoreNoneOffset -or
    $restoreCleanupOffset -le $restoreDetachOffset -or
    $restoreConfigfsOffset -le $restoreCleanupOffset -or
    $restoreAdbOffset -le $restoreConfigfsOffset -or $restoreBindingOffset -le $restoreAdbOffset) {
    throw 'Device NCM restore does not quiesce legacy configfs before returning ownership to Gadget HAL ADB'
}
$downRequestStart = $productCtlSource.IndexOf('ncm_down_request()')
$downStart = $productCtlSource.IndexOf('ncm_down()')
$statusStart = $productCtlSource.IndexOf("`nstatus()")
if ($downRequestStart -lt 0 -or $downStart -le $downRequestStart -or $statusStart -le $downStart) {
    throw 'Device NCM teardown boundaries are missing'
}
$downRequestSource = $productCtlSource.Substring($downRequestStart, $downStart - $downRequestStart)
if (-not $downRequestSource.Contains('setprop ctl.start "$NCM_TEARDOWN_SERVICE"') -or
    -not $downRequestSource.Contains('write_runtime_file "$NCM_STATE" stopping')) {
    throw 'Device NCM teardown request is not delegated to init with a durable stopping state'
}
$downSource = $productCtlSource.Substring($downStart, $statusStart - $downStart)
$restoreOffset = $downSource.IndexOf('restore_ncm_usb_backend')
$stoppingOffset = $downSource.IndexOf('write_runtime_file "$NCM_STATE" stopping')
$stoppedOffset = $downSource.IndexOf('write_runtime_file "$NCM_STATE" stopped')
 $stopProxyOffset = $downSource.IndexOf('stop_proxies')
if ($stoppingOffset -lt 0 -or $stopProxyOffset -lt 0 -or $restoreOffset -lt 0 -or $stoppedOffset -lt 0 -or
    $stoppingOffset -gt $stopProxyOffset -or
    $stoppingOffset -gt $restoreOffset -or $restoreOffset -gt $stoppedOffset) {
    throw 'Device NCM teardown does not mark stopping before data-plane cleanup'
}
$upSource = $productCtlSource.Substring($upStart, $downStart - $upStart)
$liveCheckOffset = $upSource.IndexOf('ncm_data_plane_live && die "NCM is already ready"')
$staleOffset = $upSource.IndexOf('write_runtime_file "$NCM_STATE" stale')
if ($liveCheckOffset -lt 0 -or $staleOffset -lt $liveCheckOffset) {
    throw 'Device NCM up path still trusts a ready marker without live data-plane validation'
}
$reconcileStart = $productCtlSource.IndexOf('ncm_reconcile()')
$watchdogStart = $productCtlSource.IndexOf('ncm_watchdog()')
if ($reconcileStart -lt 0 -or $watchdogStart -le $reconcileStart) {
    throw 'Device NCM reconciliation boundaries are missing'
}
$reconcileSource = $productCtlSource.Substring($reconcileStart, $watchdogStart - $reconcileStart)
if ($reconcileSource.Contains('prepare_ncm_usb_backend') -or
    $reconcileSource.Contains('restore_ncm_usb_backend')) {
    throw 'Device NCM reconciliation unexpectedly changes USB composition'
}
$watchdogSource = $productCtlSource.Substring($watchdogStart, $upStart - $watchdogStart)
if (-not $watchdogSource.Contains('starting|awaiting-host)') -or
    -not $watchdogSource.Contains('ready|stale)') -or
    -not $watchdogSource.Contains('! ncm_usb_identity_ready') -or
    $watchdogSource.Contains('reassert_ncm_usb_backend') -or
    -not $watchdogSource.Contains('watchdog.backend-identity retry-pending') -or
    -not $watchdogSource.Contains('! ncm_usb_backend_live')) {
    throw 'Device NCM watchdog does not defer a configured gadget descriptor drift to lifecycle recovery'
}
foreach ($contract in @(
    'service vendor.membridge_ncm_teardown',
    'membridge-productctl ncm-down --restore-adb',
    'service vendor.membridge_ncm_watchdog',
    'membridge-productctl ncm-watchdog',
    'capabilities NET_ADMIN NET_RAW',
    'seclabel u:r:ksu:s0'
)) {
    if (-not $moduleInitRcSource.Contains($contract)) {
        throw "NCM watchdog init service contract is missing: $contract"
    }
}
if ([regex]::Matches($moduleInitRcSource, '(?m)^    group root usb$').Count -ne 3) {
    throw 'NCM init services do not all retain the USB traversal group'
}
if (-not $moduleServiceSource.Contains('setprop ctl.start vendor.membridge_ncm_watchdog') -or
    -not $moduleUninstallSource.Contains('setprop ctl.stop vendor.membridge_ncm_watchdog')) {
    throw 'NCM watchdog lifecycle integration is incomplete'
}
foreach ($contract in @(
        'service vendor.uhidbridge_daemon',
        'uhid_daemon --require-init-socket',
        'socket uhidbridge stream 0660 root 2919 u:object_r:vendor_uhidbridge_socket:s0',
        'service vendor.uhidbridge_tls_ncm0',
        'service vendor.uhidbridge_tls_usb0',
        '--listen 192.168.42.1:27444',
        '--peer-ip 192.168.42.2'
    )) {
    if (-not $moduleInitRcSource.Contains($contract)) {
        throw "UHID init service contract is missing: $contract"
    }
}
foreach ($contract in @(
        'UHID_PORT=27444',
        '--dport "$UHID_PORT"',
        '--sport "$UHID_PORT"',
        'setprop ctl.start vendor.uhidbridge_daemon',
        'setprop ctl.start "vendor.uhidbridge_tls_$iface"',
        'setprop ctl.stop vendor.uhidbridge_tls_ncm0',
        'setprop ctl.stop vendor.uhidbridge_tls_usb0',
        'setprop ctl.stop vendor.uhidbridge_daemon',
        '[ -S /dev/socket/uhidbridge ]',
        'grep -Fq "$DEVICE_IP%$iface:$UHID_PORT"'
    )) {
    if (-not $productCtlSource.Contains($contract)) {
        throw "UHID NCM controller contract is missing: $contract"
    }
}
foreach ($contract in @(
        'copy_executable "$SOURCE_BIN/uhid_daemon"',
        'u:object_r:vendor_uhidbridge_exec:s0',
        'copy_executable "$SOURCE_BIN/uhid_tls_bridge"',
        'u:object_r:vendor_uhidbridge_proxy_exec:s0',
        '[ -c /dev/uhid ]'
    )) {
    if (-not $modulePostFsSource.Contains($contract)) {
        throw "UHID module staging contract is missing: $contract"
    }
}
foreach ($contract in @(
        'type vendor_uhidbridge domain',
        'type vendor_uhidbridge_proxy domain',
        'type vendor_uhidbridge_socket file_type',
        'type_transition init vendor_uhidbridge_exec process vendor_uhidbridge',
        'type_transition init vendor_uhidbridge_proxy_exec process vendor_uhidbridge_proxy',
        'allow vendor_uhidbridge uhid_device chr_file { getattr open read write }',
        'allow vendor_uhidbridge vendor_membridge_data_file dir { getattr search }',
        'allow vendor_uhidbridge shell_data_file dir search',
        'allow vendor_uhidbridge shell_test_data_file dir search',
        'allow vendor_uhidbridge_proxy shell_data_file dir search',
        'allow vendor_uhidbridge_proxy shell_test_data_file dir search',
        'allow vendor_uhidbridge vendor_uhidbridge unix_dgram_socket { connect create getattr getopt read setopt shutdown write }',
        'allow vendor_uhidbridge system_prop file { getattr map open read }',
        'allow vendor_uhidbridge_proxy vendor_uhidbridge unix_stream_socket connectto'
    )) {
    if (-not $modulePolicySource.Contains($contract)) {
        throw "UHID SELinux contract is missing: $contract"
    }
}
foreach ($contract in @(
        '$uhidBuild =',
        '$uhidTlsBuild =',
        "Join-Path `$vendorBin 'uhid_daemon'",
        "Join-Path `$vendorBin 'uhid_tls_bridge'",
        '$uhidDaemon,',
        '$uhidTlsBridge,',
        'function New-NormalizedModuleZip',
        ".Replace('\', '/')"
    )) {
    if (-not $productBuildSource.Contains($contract)) {
        throw "UHID product packaging contract is missing: $contract"
    }
}
if ($productBuildSource.Contains('Compress-Archive')) {
    throw 'Product build still emits platform-dependent ZIP entry separators'
}
foreach ($contract in @(
        '#define INIT_SOCKET_ENV "ANDROID_SOCKET_uhidbridge"',
        'strcmp(argv[i], "--require-init-socket")',
        'listener == -ENOENT && !require_init_socket',
        'adopt_init_listener(socket_path)',
        'fstat(fd, &fd_status)',
        'lstat(path, &path_status)',
        'path_status.st_gid != PROXY_UID_DEFAULT',
        '(path_status.st_mode & 0777) != 0660',
        'strcmp(address.sun_path, path) != 0'
    )) {
    if (-not $uhidDaemonSource.Contains($contract)) {
        throw "UHID init-owned socket validation is missing: $contract"
    }
}
if ($uhidDaemonSource -match 'fstat\(fd, &status\)' -or
    $uhidDaemonSource -match '(?<![A-Za-z0-9_])status\.st_uid != 0' -or
    $uhidDaemonSource -match '\(status\.st_mode & 0777\) != 0660') {
    throw 'UHID init socket validation still reads path ownership from the socket FD inode'
}
if (-not $moduleUninstallSource.Contains('setprop ctl.stop vendor.uhidbridge_daemon') -or
    -not $moduleUninstallSource.Contains('setprop ctl.stop vendor.uhidbridge_tls_ncm0') -or
    -not $moduleUninstallSource.Contains('setprop ctl.stop vendor.uhidbridge_tls_usb0')) {
    throw 'UHID uninstall lifecycle integration is incomplete'
}
if ($lifecycleSource.Contains("notmatch 'daemon=2'")) {
    throw 'Lifecycle still uses the legacy daemon=2 INFO gate'
}
$legacyForwardList = "Invoke-Adb -Arguments @('-s', " + '$Serial' + ", 'forward', '--list')"
if (-not $lifecycleSource.Contains("Invoke-Adb -Arguments @('forward', '--list')") -or
    $lifecycleSource.Contains($legacyForwardList)) {
    throw 'Lifecycle ADB forward gate must use the host-wide forward list while NCM-only'
}
if ($lifecycleSource.Contains('printf "%s\n')) {
    throw 'Lifecycle still uses a shell-escaped device identity query'
}
if ($lifecycleSource.Contains('host_state=$(if')) {
    throw 'Lifecycle still labels credential state as Host NCM state'
}
if ($lifecycleSource.Contains("Join-Path (Join-Path `$StoreRoot 'devices') `$DeviceSerial")) {
    throw 'Lifecycle still uses the transport serial as the persistent credential-store key'
}
if ([regex]::Matches($lifecycleSource, '\$deviceStore = Get-DeviceStorePath').Count -ne 6) {
    throw 'Lifecycle does not route every persistent credential-store lookup through Get-DeviceStorePath'
}
$connectStart = $lifecycleSource.IndexOf('function Invoke-NcmConnect')
$disconnectStart = $lifecycleSource.IndexOf('function Invoke-NcmDisconnect')
if ($connectStart -lt 0 -or $disconnectStart -le $connectStart) {
    throw 'Lifecycle connect/disconnect boundaries are missing'
}
$connectSource = $lifecycleSource.Substring($connectStart, $disconnectStart - $connectStart)
if (-not $connectSource.Contains("if (-not (Test-DirectNcmHostRoute))")) {
    throw 'Lifecycle does not validate the direct USB NCM route after Host configuration'
}
foreach ($source in @($lifecycleSource, $hostSource)) {
    if ($source -notmatch '\^UsbNcm Host Device\(\?: #\\d\+\)\?\$' -or
        $source -notmatch '\^USB\\\\VID_05C6&PID_908C&MI_00\\\\') {
        throw 'NCM adapter identity does not accept numbered Windows instances of the MI_00 function'
    }
    if ($source -match "InterfaceDescription -eq 'UsbNcm Host Device'" -or
        $source -match "description -eq 'UsbNcm Host Device'") {
        throw 'NCM adapter identity still requires an unnumbered Windows description'
    }
}
if (-not $lifecycleSource.Contains('Find-NetRoute') -or
    -not $lifecycleSource.Contains("-RemoteIPAddress '192.168.42.1'") -or
    -not $lifecycleSource.Contains("-LocalIPAddress '192.168.42.2'") -or
    $lifecycleSource -notmatch '(?s)Select-EffectiveNetRouteEntries\s+-Entries\s+@\(Find-NetRoute') {
    throw 'Lifecycle does not verify the effective route to the NCM endpoint'
}
if (-not $connectSource.Contains("-AllowFailure") -or
    -not $connectSource.Contains("-notin @(0, 255)")) {
    throw 'Lifecycle does not handle the expected ADB disconnect during NCM setup'
}
if (-not $lifecycleSource.Contains('function Invoke-NcmDownForAdbRecovery') -or
    $lifecycleSource.Split('Invoke-NcmDownForAdbRecovery').Count -lt 4) {
    throw 'Lifecycle does not use the guarded ADB recovery teardown consistently'
}
$rollbackStart = $connectSource.IndexOf('$rollbackErrors =')
if ($rollbackStart -lt 0) {
    throw 'Lifecycle rollback block is missing'
}
$rollbackSource = $connectSource.Substring($rollbackStart)
$hostCleanupOffset = $rollbackSource.IndexOf('Invoke-NcmHostOperation -Operation remove')
$deviceCleanupOffset = $rollbackSource.IndexOf('Invoke-NcmDownForAdbRecovery -Serial $Serial')
if ($hostCleanupOffset -lt 0 -or $deviceCleanupOffset -lt 0 -or
    $deviceCleanupOffset -gt $hostCleanupOffset) {
    throw 'Lifecycle rollback removes Host NCM state before device ADB recovery is confirmed'
}
if ($rollbackSource.IndexOf('Get-DeviceNcmDiagnosticSummary -Serial $Serial') -lt $deviceCleanupOffset -or
    $rollbackSource.IndexOf('Write-NcmRecoveryRequired -Serial $Serial') -lt $deviceCleanupOffset -or
    $rollbackSource.IndexOf('Host NCM state was retained') -lt $deviceCleanupOffset) {
    throw 'Lifecycle rollback does not collect device USB backend diagnostics after ADB recovery'
}
if ($rollbackSource.IndexOf('if (-not $deviceRecovered)') -lt $deviceCleanupOffset -or
    $rollbackSource.IndexOf('if (-not $deviceRecovered)') -gt $hostCleanupOffset) {
    throw 'Lifecycle rollback does not fail closed before Host NCM cleanup'
}
$adoptStart = $lifecycleSource.IndexOf('function Invoke-NcmAdoptExisting')
$disconnectSource = $lifecycleSource.Substring($disconnectStart, $adoptStart - $disconnectStart)
if ($disconnectSource.IndexOf('Invoke-NcmDownForAdbRecovery -Serial $Serial') -lt 0 -or
    $disconnectSource.IndexOf('Invoke-NcmHostOperation -Operation remove') -lt 0 -or
    $disconnectSource.IndexOf('Invoke-NcmDownForAdbRecovery -Serial $Serial') -gt
        $disconnectSource.IndexOf('Invoke-NcmHostOperation -Operation remove') -or
    -not $disconnectSource.Contains('Host NCM state was retained')) {
    throw 'Lifecycle disconnect does not preserve Host state until ADB restore is confirmed'
}
$applyRollbackStart = $productCtlSource.IndexOf('rollback_ncm()')
$applyRollbackEnd = $productCtlSource.IndexOf('trap rollback_ncm EXIT HUP INT TERM')
$applyRollbackSource = $productCtlSource.Substring(
    $applyRollbackStart,
    $applyRollbackEnd - $applyRollbackStart
)
foreach ($contract in @(
        'stop_proxies',
        'ip -4 addr del',
        'rm -f "$DATA/ncm.interface"',
        'restore_state=stopped',
        'restore_state=restore-failed'
    )) {
    if (-not $applyRollbackSource.Contains($contract)) {
        throw "Device uncommitted NCM rollback cleanup is missing: $contract"
    }
}
$hostCommitOffset = $applySource.IndexOf('wait_ncm_host_commit')
$readyOffset = $applySource.IndexOf('write_runtime_file "$NCM_STATE" ready')
if ($hostCommitOffset -lt 0 -or $readyOffset -lt 0 -or $hostCommitOffset -gt $readyOffset) {
    throw 'Device marks NCM ready before authenticated Host commit'
}
if (-not $moduleInitRcSource.Contains('--ncm-commit-file /data/vendor/membridge/ncm.host-commit')) {
    throw 'NCM proxy services do not receive the fixed Host commit marker'
}
foreach ($contract in @(
    '-PolicyStore ActiveStore',
    'Expected exactly one newly usable USB network adapter',
    'Invoke-NcmConfigurationTransaction',
    'Invoke-NcmCleanupTransaction',
    'Select-NcmAdapterForAdoption',
    'Get-NcmExternalAdoptionState',
    'Test-NcmExternalAdoptionPending',
    'Wait-NcmExternalAdapterState',
    'network_ownership',
    'dhcp_observed',
    'external-network-state-retained',
    'Get-RecordedNcmHealth',
    'record_state',
    'host_l3',
    'Temporary NCM Host address did not become Preferred',
    'Remove-NetIPAddress',
    'adapter-unavailable-without-residual-state',
    "Get-NetRoute -AddressFamily IPv4 -DestinationPrefix '192.168.42.0/30'"
)) {
    if (-not $hostSource.Contains($contract)) {
        throw "Host NCM contract is missing: $contract"
    }
}
$adoptStart = $hostSource.IndexOf('function Invoke-Adopt')
$hostApplyStart = $hostSource.IndexOf('function Invoke-Apply')
$ownershipStart = $hostSource.IndexOf('function Get-NcmNetworkOwnership')
$removeStart = $hostSource.IndexOf('function Invoke-Remove')
$statusStart = $hostSource.IndexOf('function Invoke-Status')
if ($hostApplyStart -lt 0 -or $adoptStart -le $hostApplyStart -or
    $ownershipStart -le $adoptStart -or
    $removeStart -le $ownershipStart -or $statusStart -le $removeStart) {
    throw 'Host NCM external adoption function boundaries are missing'
}
$hostApplySource = $hostSource.Substring($hostApplyStart, $adoptStart - $hostApplyStart)
if ($hostApplySource.IndexOf('Wait-NcmExternalAdapterState') -lt 0 -or
    $hostApplySource.IndexOf('Write-NcmExternalActiveState') -lt 0 -or
    $hostApplySource.IndexOf('Wait-NcmExternalAdapterState') -gt
        $hostApplySource.IndexOf('Assert-AdapterSafeForNcm')) {
    throw 'Host NCM apply does not adopt an exact Windows-restored address before managed configuration'
}
$adoptSource = $hostSource.Substring($adoptStart, $ownershipStart - $adoptStart)
if ($adoptSource.IndexOf('Wait-NcmExternalAdapterState') -lt 0 -or
    $adoptSource.IndexOf('Write-NcmExternalActiveState') -lt 0 -or
    $adoptSource.IndexOf('Invoke-Apply -AdoptAdapter') -lt 0 -or
    $adoptSource.IndexOf('Wait-NcmExternalAdapterState') -gt
        $adoptSource.IndexOf('Invoke-Apply -AdoptAdapter')) {
    throw 'Host NCM adoption does not evaluate exact external state before the managed apply path'
}
$removeSource = $hostSource.Substring($removeStart, $statusStart - $removeStart)
$externalRemovalOffset = $removeSource.IndexOf('external-network-state-retained')
$cleanupOffset = $removeSource.IndexOf('Invoke-NcmCleanupTransaction')
if ($externalRemovalOffset -lt 0 -or $cleanupOffset -lt 0 -or $externalRemovalOffset -gt $cleanupOffset) {
    throw 'External NCM record cleanup is not isolated from managed network cleanup'
}

& $hostHelper -Command selftest
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $lifecycle -Command selftest

$testRoot = Join-Path ([IO.Path]::GetTempPath()) (
    'membridge-ncm-lifecycle-test-' + [Guid]::NewGuid().ToString('N')
)
try {
    & $hostHelper -Command snapshot -SessionId 'snapshot-test' -StoreRoot $testRoot | Out-Null
    $sessionRoot = Join-Path $testRoot 'ncm\sessions\snapshot-test'
    $baseline = [IO.File]::ReadAllText(
        (Join-Path $sessionRoot 'baseline.json'),
        [Text.UTF8Encoding]::new($false)
    ) | ConvertFrom-Json
    $result = [IO.File]::ReadAllText(
        (Join-Path $sessionRoot 'snapshot-result.json'),
        [Text.UTF8Encoding]::new($false)
    ) | ConvertFrom-Json
    if ([int]$baseline.schema -ne 1 -or @($baseline.adapters).Count -lt 1 -or
        -not [bool]$result.ok -or [string]$result.command -ne 'snapshot') {
        throw 'NCM snapshot/result round trip failed'
    }
    if (Test-Path -LiteralPath (Join-Path $testRoot 'ncm\active.json')) {
        throw 'Read-only NCM snapshot unexpectedly created active Host state'
    }
    $firstResultRaw = [IO.File]::ReadAllText(
        (Join-Path $sessionRoot 'snapshot-result.json'),
        [Text.UTF8Encoding]::new($false)
    )
    Start-Sleep -Milliseconds 100
    & $hostHelper -Command snapshot -SessionId 'snapshot-test' -StoreRoot $testRoot | Out-Null
    $secondResultRaw = [IO.File]::ReadAllText(
        (Join-Path $sessionRoot 'snapshot-result.json'),
        [Text.UTF8Encoding]::new($false)
    )
    if ($secondResultRaw -eq $firstResultRaw) {
        throw 'Atomic NCM result replacement did not update the file'
    }
    $healthOutput = @(& $hostHelper -Command status -StoreRoot $testRoot 2>&1 | ForEach-Object {
        $_.ToString()
    })
    $health = [string]::Join("`n", $healthOutput) | ConvertFrom-Json
    if ([string]$health.record_state -ne 'absent' -or [string]$health.host_l3 -ne 'absent') {
        throw 'NCM status without a record did not report absent live state'
    }

    $credentialRoot = Join-Path $testRoot 'credential-store'
    $stableDeviceStore = Join-Path $credentialRoot 'devices\479dd1a7'
    $generationDirectory = Join-Path $stableDeviceStore 'generations\migrate-test'
    New-Item -ItemType Directory -Path $generationDirectory -Force | Out-Null
    [IO.File]::WriteAllText(
        (Join-Path $stableDeviceStore 'state.json'),
        "{`"schema`":1,`"current`":`"migrate-test`",`"previous`":null,`"revoked`":false}`n",
        [Text.UTF8Encoding]::new($false)
    )
    [IO.File]::WriteAllText(
        (Join-Path $generationDirectory 'metadata.json'),
        "{`"schema`":1,`"client_fingerprint_sha256`":`"$($('a' * 64))`",`"client_not_after_utc`":`"2099-01-01T00:00:00Z`"}`n",
        [Text.UTF8Encoding]::new($false)
    )
    $fakeAdb = Join-Path $testRoot 'mdns-adb.cmd'
    [IO.File]::WriteAllText($fakeAdb, @'
@echo off
if /I "%~1"=="forward" if /I "%~2"=="--list" exit /b 0
if /I "%~1"=="-s" if /I "%~3"=="get-state" (
  echo device
  exit /b 0
)
if /I "%~1"=="-s" if /I "%~3"=="shell" (
  echo usb=adb selinux=Enforcing
  echo ncm.state=stopped
  echo credentials.state=active
  exit /b 0
)
echo unexpected adb arguments: %* 1>&2
exit /b 7
'@, [Text.Encoding]::ASCII)
    $transportSerial = 'adb-479dd1a7-YcALkw._adb-tls-connect._tcp'
    $expectedCredentialStore = Join-Path $generationDirectory 'host.mbcred'
    $resolvedOutput = @(& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $lifecycle `
            -Command status -DeviceSerial $transportSerial -CredentialDeviceId '479dd1a7' `
            -StoreRoot $credentialRoot -Adb $fakeAdb 2>&1 |
        ForEach-Object { $_.ToString() })
    $resolvedText = [string]::Join("`n", $resolvedOutput)
    if ($resolvedText -notmatch '(?m)^credential_state=active$' -or
        -not $resolvedText.Contains("credential_store=$expectedCredentialStore")) {
        throw 'mDNS transport serial did not resolve the explicit credential device ID'
    }
    $defaultOutput = @(& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $lifecycle `
            -Command status -DeviceSerial $transportSerial -StoreRoot $credentialRoot -Adb $fakeAdb 2>&1 |
        ForEach-Object { $_.ToString() })
    if ([string]::Join("`n", $defaultOutput) -notmatch '(?m)^credential_state=unpaired$') {
        throw 'Lifecycle changed the default transport-serial credential-store behavior'
    }
} finally {
    $resolvedTemp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
    $resolvedTest = [IO.Path]::GetFullPath($testRoot)
    if (-not $resolvedTest.StartsWith($resolvedTemp, [StringComparison]::OrdinalIgnoreCase) -or
        [IO.Path]::GetFileName($resolvedTest) -notlike 'membridge-ncm-lifecycle-test-*') {
        throw "Refusing to remove unexpected test directory: $resolvedTest"
    }
    if (Test-Path -LiteralPath $resolvedTest) {
        Remove-Item -LiteralPath $resolvedTest -Recurse -Force
    }
}

Write-Host 'MEMBRIDGE NCM LIFECYCLE TESTS PASS'
