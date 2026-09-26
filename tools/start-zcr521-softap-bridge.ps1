param(
    [ValidateSet('run', 'show-config', 'firewall-apply', 'firewall-remove', 'firewall-status')]
    [string]$Action = 'run'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$node = (Get-Command node.exe -ErrorAction SilentlyContinue).Source
if (-not $node -or -not (Test-Path -LiteralPath $node -PathType Leaf)) {
    $node = 'D:\Apps\NodeJS\node.exe'
}
if (-not (Test-Path -LiteralPath $node -PathType Leaf)) {
    throw "Node.js executable not found: $node"
}

$bridge = Join-Path $PSScriptRoot 'zcr521-softap-bridge.mjs'
if (-not (Test-Path -LiteralPath $bridge -PathType Leaf)) {
    throw "Bridge script is missing: $bridge"
}

$logDir = Join-Path $env:LOCALAPPDATA 'Neno\ZCR521'
$logPath = Join-Path $logDir 'softap-bridge.log'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null

function Write-BridgeLog {
    param([Parameter(Mandatory)][string]$Message)

    $stamp = [DateTime]::UtcNow.ToString('o')
    try {
        Add-Content -LiteralPath $logPath -Value "[$stamp] [launcher] $Message" -Encoding utf8NoBOM -ErrorAction Stop
    } catch {
        # A running bridge holds the log open for its whole session; an operator
        # running a status or firewall action from a second shell must not fail
        # just because launcher logging is unavailable.
        Write-Verbose "launcher log unavailable: $($_.Exception.Message)"
    }
}

function Get-EnvOrDefault {
    param(
        [Parameter(Mandatory)][string]$Name,
        [Parameter(Mandatory)][AllowEmptyString()][string]$Default
    )

    $value = [Environment]::GetEnvironmentVariable($Name)
    if ([string]::IsNullOrWhiteSpace($value)) { return $Default }
    return $value
}

function Get-BridgePort {
    $raw = [Environment]::GetEnvironmentVariable('ZCR521_BRIDGE_PORT')
    $parsed = 0
    if ([string]::IsNullOrWhiteSpace($raw) -or -not [int]::TryParse($raw, [ref]$parsed)) { return 5323 }
    return $parsed
}

# Inbound firewall rule scope is derived from the bridge listener and the
# allowlist the bridge itself enforces. Loopback entries are dropped: Windows
# Firewall does not gate loopback traffic, so they cannot appear in a rule.
function Get-FirewallRulePlan {
    $listenAddress = Get-EnvOrDefault -Name 'ZCR521_BRIDGE_HOST' -Default '127.0.0.1'
    $listenPort = Get-BridgePort
    $allow = Get-EnvOrDefault -Name 'ZCR521_BRIDGE_ALLOW' -Default ''

    if ($listenAddress -eq '127.0.0.1' -or $listenAddress -eq '::1') {
        throw 'the bridge is bound to loopback; no inbound firewall rule is needed or possible'
    }
    if ([string]::IsNullOrWhiteSpace($allow)) {
        throw 'ZCR521_BRIDGE_ALLOW is empty; the bridge refuses a non-loopback bind without an allowlist'
    }
    $tokens = @($allow -split '[,\s]+' | Where-Object { $_ })
    if ($tokens -contains '*') {
        throw "ZCR521_BRIDGE_ALLOW contains '*'; refusing to publish an any-source inbound rule"
    }
    $remote = @($tokens | Where-Object { $_ -ne '127.0.0.0/8' -and $_ -ne '::1/128' })
    if ($remote.Count -eq 0) {
        throw 'ZCR521_BRIDGE_ALLOW has no non-loopback entry; refusing to create an empty-scope rule'
    }
    return [ordered]@{
        RuleName     = Get-EnvOrDefault -Name 'ZCR521_FIREWALL_RULE_NAME' -Default 'Neno ZCR521 MCP Bridge'
        ListenAddress = $listenAddress
        ListenPort   = $listenPort
        Remote       = $remote
        Profiles     = @((Get-EnvOrDefault -Name 'ZCR521_FIREWALL_PROFILES' -Default 'Private') -split '[,\s]+' | Where-Object { $_ })
    }
}

function Remove-BridgeFirewallRule {
    param([Parameter(Mandatory)][string]$RuleName)

    $existing = @(Get-NetFirewallRule -DisplayName $RuleName -ErrorAction SilentlyContinue)
    if ($existing.Count -eq 0) { return 0 }
    $existing | Remove-NetFirewallRule -ErrorAction Stop
    return $existing.Count
}

function Invoke-FirewallAction {
    param([Parameter(Mandatory)][string]$Mode)

    $plan = Get-FirewallRulePlan
    switch ($Mode) {
        'status' {
            $rules = @(Get-NetFirewallRule -DisplayName $plan.RuleName -ErrorAction SilentlyContinue)
            if ($rules.Count -eq 0) {
                Write-BridgeLog "firewall status: rule '$($plan.RuleName)' is not present"
                Write-Output "rule '$($plan.RuleName)': not present"
                return 0
            }
            foreach ($rule in $rules) {
                $addressFilter = $rule | Get-NetFirewallAddressFilter
                $portFilter = $rule | Get-NetFirewallPortFilter
                $summary = "rule '$($rule.DisplayName)' enabled=$($rule.Enabled) direction=$($rule.Direction) action=$($rule.Action) local=$($addressFilter.LocalAddress -join ',') remote=$($addressFilter.RemoteAddress -join ',') port=$($portFilter.LocalPort -join ',') profile=$($rule.Profile)"
                Write-BridgeLog "firewall status: $summary"
                Write-Output $summary
            }
            return 0
        }
        'remove' {
            $removed = Remove-BridgeFirewallRule -RuleName $plan.RuleName
            Write-BridgeLog "firewall remove: $removed rule(s) named '$($plan.RuleName)' removed"
            Write-Output "removed $removed rule(s) named '$($plan.RuleName)'"
            return 0
        }
        'apply' {
            $removed = Remove-BridgeFirewallRule -RuleName $plan.RuleName
            $rule = New-NetFirewallRule `
                -DisplayName $plan.RuleName `
                -Direction Inbound `
                -Action Allow `
                -Protocol TCP `
                -LocalAddress $plan.ListenAddress `
                -LocalPort $plan.ListenPort `
                -RemoteAddress $plan.Remote `
                -Profile $plan.Profiles `
                -ErrorAction Stop
            $summary = "rule '$($plan.RuleName)' applied: local=$($plan.ListenAddress):$($plan.ListenPort) remote=$($plan.Remote -join ',') profile=$($plan.Profiles -join ',') (replaced=$removed)"
            Write-BridgeLog "firewall apply: $summary"
            Write-Output $summary
            return 0
        }
        default { throw "unsupported firewall action: $Mode" }
    }
}

# Keep the resolver on the same PowerShell runtime used by the scheduled task.
$env:ZCR521_PWSH = Join-Path $PSHOME 'pwsh.exe'
# Allow the boot bridge to repair only the authenticated MemBridge data path.
# Overlay remains Feed/watchdog-gated and is never started here.
$env:ZCR521_MEMBRIDGE_REPAIR_ENABLED = '1'
$env:ZCR521_MEMBRIDGE_REPAIR_SCRIPT = 'D:\DeltaForce_Reverse\dfm_l3\tools\softap_path_repair.py'
$env:ZCR521_MEMBRIDGE_CLIENT = 'D:\Neno-Ksu-GKI\tools\membridge\membridge_client.py'
$env:ZCR521_MEMBRIDGE_PYTHON = 'D:\Apps\Python312\python.exe'
$env:ZCR521_MEMBRIDGE_DEVICE_ID = '479dd1a7'
$env:ZCR521_ENDPOINT_CACHE_MS = Get-EnvOrDefault -Name 'ZCR521_ENDPOINT_CACHE_MS' -Default '30000'
$env:ZCR521_ENDPOINT_STALE_MAX_MS = Get-EnvOrDefault -Name 'ZCR521_ENDPOINT_STALE_MAX_MS' -Default '15000'
$env:ZCR521_RESOLVE_FAILURE_CACHE_MS = Get-EnvOrDefault -Name 'ZCR521_RESOLVE_FAILURE_CACHE_MS' -Default '3000'
$env:ZCR521_MAINTENANCE_MS = Get-EnvOrDefault -Name 'ZCR521_MAINTENANCE_MS' -Default '5000'
$env:ZCR521_RESOLVE_ATTEMPTS = Get-EnvOrDefault -Name 'ZCR521_RESOLVE_ATTEMPTS' -Default '1'
$env:ZCR521_MEMBRIDGE_PROBE_INTERVAL_MS = Get-EnvOrDefault -Name 'ZCR521_MEMBRIDGE_PROBE_INTERVAL_MS' -Default '10000'
$env:ZCR521_MEMBRIDGE_REPAIR_COOLDOWN_MS = Get-EnvOrDefault -Name 'ZCR521_MEMBRIDGE_REPAIR_COOLDOWN_MS' -Default '60000'
$env:ZCR521_MEMBRIDGE_BUSY_GUARD_ENABLED = Get-EnvOrDefault -Name 'ZCR521_MEMBRIDGE_BUSY_GUARD_ENABLED' -Default '1'
$env:ZCR521_GATEWAY_MCP_PATH = Get-EnvOrDefault -Name 'ZCR521_GATEWAY_MCP_PATH' -Default '/mcp-gateway'
$env:ZCR521_GATEWAY_BODY_MAX_BYTES = Get-EnvOrDefault -Name 'ZCR521_GATEWAY_BODY_MAX_BYTES' -Default '1048576'
$env:ZCR521_FEED_LAUNCHER = Get-EnvOrDefault -Name 'ZCR521_FEED_LAUNCHER' -Default 'D:\DeltaForce_Reverse\dfm_l3\start_l3_auto.work.ps1'
$env:ZCR521_FEED_WORKDIR = Get-EnvOrDefault -Name 'ZCR521_FEED_WORKDIR' -Default 'D:\DeltaForce_Reverse\dfm_l3'
$env:ZCR521_FEED_STATUS_PATTERN = Get-EnvOrDefault -Name 'ZCR521_FEED_STATUS_PATTERN' -Default 'esp_hud_feed\.py'
$env:ZCR521_DEVICE_OVERLAY_CONTROL = Get-EnvOrDefault -Name 'ZCR521_DEVICE_OVERLAY_CONTROL' -Default '/data/adb/dfm-esp/overlay-control.sh'
$env:ZCR521_DEVICE_PRODUCTCTL = Get-EnvOrDefault -Name 'ZCR521_DEVICE_PRODUCTCTL' -Default '/data/vendor/membridge/bin/membridge-productctl'
if (-not $env:ZCR521_LAN_RESOLVER) {
    $env:ZCR521_LAN_RESOLVER = Join-Path $PSScriptRoot 'lan-discovery.ps1'
}

# SoftAP stays the default link. Setting ZCR521_LAN_HOST selects auto so the
# LAN leg participates in fallback order softap -> lan -> usb without changing
# the behaviour of an unconfigured host.
# A DHCP change must not leave a pinned LAN source from an earlier WLAN lease.
# If the configured source is no longer present locally, clear it and let the
# resolver select the single current preferred on-link private address.
if ($env:ZCR521_LAN_HOST -and $env:ZCR521_LAN_SOURCE) {
    $sourcePresent = @(Get-NetIPAddress -AddressFamily IPv4 -IPAddress $env:ZCR521_LAN_SOURCE -ErrorAction SilentlyContinue |
        Where-Object { -not $_.SkipAsSource -and $_.AddressState -eq 'Preferred' }).Count -gt 0
    if (-not $sourcePresent) {
        Write-BridgeLog "lan source $($env:ZCR521_LAN_SOURCE) is not a current Preferred IPv4 address; clearing stale pin"
        $env:ZCR521_LAN_SOURCE = ''
    }
}
if (-not $env:ZCR521_TRANSPORT) {
    if ($env:ZCR521_LAN_HOST) {
        $env:ZCR521_TRANSPORT = 'auto'
    } else {
        $env:ZCR521_TRANSPORT = 'softap'
    }
}
# USB/ADB is a development fallback: it is only wired when the selected
# transport can actually reach it.
if ($env:ZCR521_TRANSPORT -in @('usb', 'auto') -and -not $env:ZCR521_ADB) {
    $env:ZCR521_ADB = 'D:\Apps\AndroidPlatformTools\platform-tools\adb.exe'
}

# Read-only view of what the launcher resolved: no bridge start, no firewall
# change, and the bridge token is reported as a boolean, never by value.
if ($Action -eq 'show-config') {
    $plan = [ordered]@{
        action            = 'show-config'
        transport         = $env:ZCR521_TRANSPORT
        bridge_host       = Get-EnvOrDefault -Name 'ZCR521_BRIDGE_HOST' -Default '127.0.0.1'
        bridge_port       = Get-BridgePort
        phone_port        = Get-EnvOrDefault -Name 'ZCR521_PHONE_PORT' -Default '5322'
        usb_forward_port  = Get-EnvOrDefault -Name 'ZCR521_USB_FORWARD_PORT' -Default '5324'
        lan_host          = Get-EnvOrDefault -Name 'ZCR521_LAN_HOST' -Default ''
        lan_source        = Get-EnvOrDefault -Name 'ZCR521_LAN_SOURCE' -Default ''
        lan_probe         = Get-EnvOrDefault -Name 'ZCR521_LAN_PROBE_ENABLED' -Default '1'
        allow             = Get-EnvOrDefault -Name 'ZCR521_BRIDGE_ALLOW' -Default ''
        token_required    = [bool]$env:ZCR521_BRIDGE_TOKEN
        firewall_hook     = Get-EnvOrDefault -Name 'ZCR521_FIREWALL_HOOK' -Default ''
        firewall_enforce  = Get-EnvOrDefault -Name 'ZCR521_FIREWALL_ENFORCE' -Default ''
        gateway_mcp_path  = $env:ZCR521_GATEWAY_MCP_PATH
        feed_launcher     = $env:ZCR521_FEED_LAUNCHER
        overlay_control   = $env:ZCR521_DEVICE_OVERLAY_CONTROL
        productctl         = $env:ZCR521_DEVICE_PRODUCTCTL
        adb               = Get-EnvOrDefault -Name 'ZCR521_ADB' -Default ''
        lan_resolver      = $env:ZCR521_LAN_RESOLVER
        log               = $logPath
    }
    Write-Output ($plan | ConvertTo-Json -Compress)
    exit 0
}

if ($Action -ne 'run') {
    Invoke-FirewallAction -Mode $Action.Replace('firewall-', '')
    exit 0
}

$firewallEnforced = $env:ZCR521_FIREWALL_ENFORCE -in @('1', 'true', 'yes', 'on')
if ($firewallEnforced) {
    try {
        Invoke-FirewallAction -Mode 'apply' | Out-Null
    } catch {
        Write-BridgeLog "firewall enforce failed (bridge still starts): $($_.Exception.Message)"
        Write-Warning "firewall enforce failed; the bridge will start with only its own allowlist: $($_.Exception.Message)"
    }
}

Write-BridgeLog "starting node gateway action=$Action transport=$($env:ZCR521_TRANSPORT) host=$(Get-EnvOrDefault -Name 'ZCR521_BRIDGE_HOST' -Default '127.0.0.1') port=$(Get-BridgePort) lan_host=$($env:ZCR521_LAN_HOST) allow=$($env:ZCR521_BRIDGE_ALLOW) token_required=$([bool]$env:ZCR521_BRIDGE_TOKEN) gateway_path=$($env:ZCR521_GATEWAY_MCP_PATH)"
Set-Location -LiteralPath $PSScriptRoot
& $node $bridge *>> $logPath
exit $LASTEXITCODE
