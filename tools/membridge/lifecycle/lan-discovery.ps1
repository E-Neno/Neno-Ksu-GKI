# Read-only LAN endpoint resolver for the optional Wi-Fi client transport.
# Unlike SoftAP discovery, the phone is not assumed to be the default gateway.
param(
    [string]$HostAddress = $env:ZCR521_LAN_HOST,
    [string]$SourceAddress = $env:ZCR521_LAN_SOURCE,
    [string]$ProfilePath = (Join-Path $PSScriptRoot 'membridge-transport-profile.json')
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Test-PrivateUnicastIpv4 {
    param([Parameter(Mandatory)][string]$Value)
    $ip = [System.Net.IPAddress]::None
    if (-not [System.Net.IPAddress]::TryParse($Value, [ref]$ip) -or $null -eq $ip) { return $false }
    if ($ip.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork) { return $false }
    $b = $ip.GetAddressBytes()
    if ($b[0] -eq 0 -or $b[0] -eq 127 -or $b[0] -ge 224) { return $false }
    return (($b[0] -eq 10) -or
        ($b[0] -eq 172 -and $b[1] -ge 16 -and $b[1] -le 31) -or
        ($b[0] -eq 192 -and $b[1] -eq 168))
}

function ConvertTo-LanJson {
    param([bool]$Ok, [string]$Reason = '', [hashtable]$Fields = @{})
    $record = [ordered]@{ schema = 1; ok = $Ok; transport = 'lan' }
    if ($Ok) {
        foreach ($entry in $Fields.GetEnumerator()) { $record[$entry.Key] = $entry.Value }
    } else {
        $record.reason = $Reason
    }
    $record | ConvertTo-Json -Compress
}

try {
    if ([string]::IsNullOrWhiteSpace($HostAddress)) { throw 'LAN host address is required (-HostAddress or ZCR521_LAN_HOST)' }
    $HostAddress = $HostAddress.Trim()
    if (-not (Test-PrivateUnicastIpv4 $HostAddress)) { throw "LAN host address is not a private IPv4 address: $HostAddress" }

    $routes = @(Find-NetRoute -RemoteIPAddress $HostAddress -AddressFamily IPv4 -ErrorAction Stop |
        Where-Object { $_.InterfaceIndex -gt 0 } |
        Sort-Object @{Expression={ if ($_.RouteMetric) { [int]$_.RouteMetric } else { 0 } }}, InterfaceIndex)
    if ($routes.Count -eq 0) { throw "no IPv4 route to LAN host $HostAddress" }
    $route = $routes[0]
    $ifindex = [int]$route.InterfaceIndex
    $adapter = Get-NetAdapter -InterfaceIndex $ifindex -ErrorAction Stop
    if ([string]$adapter.Status -ne 'Up') { throw "LAN adapter is not up: $($adapter.Name)" }

    $addresses = @(Get-NetIPAddress -InterfaceIndex $ifindex -AddressFamily IPv4 -ErrorAction Stop |
        Where-Object { $_.IPAddress -and $_.IPAddress -notlike '127.*' -and $_.IPAddress -notlike '169.254.*' })
    if ($addresses.Count -eq 0) { throw "LAN adapter has no usable IPv4 source address: $($adapter.Name)" }

    $source = [string]$SourceAddress
    if ($source) {
        if (-not (Test-PrivateUnicastIpv4 $source)) { throw "LAN source address is not a private IPv4 address: $source" }
        if (-not ($addresses | Where-Object { [string]$_.IPAddress -eq $source })) {
            throw "LAN source address $source is not assigned to adapter $($adapter.Name)"
        }
    } else {
        $routeSource = [string]$route.SourceAddress
        if ($routeSource -and ($addresses | Where-Object { [string]$_.IPAddress -eq $routeSource })) {
            $source = $routeSource
        } else {
            $source = [string]$addresses[0].IPAddress
        }
    }
    if (-not $source -or $source -eq $HostAddress) { throw 'LAN host and source addresses must differ' }

    $address = $addresses | Where-Object { [string]$_.IPAddress -eq $source } | Select-Object -First 1
    $ssid = ''
    try {
        $ssid = [string]((Get-NetConnectionProfile -InterfaceIndex $ifindex -ErrorAction Stop | Select-Object -First 1).Name)
    } catch { $ssid = '' }
    ConvertTo-LanJson -Ok $true -Fields @{
        adapter = [string]$adapter.Name
        interface_guid = [string]$adapter.InterfaceGuid
        ifindex = $ifindex
        gateway = $HostAddress
        source = $source
        prefix_length = [int]$address.PrefixLength
        ssid = $ssid
    }
    exit 0
} catch {
    ConvertTo-LanJson -Ok $false -Reason ([string]$_.Exception.Message)
    exit 1
}
