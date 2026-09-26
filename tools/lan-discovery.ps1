# Read-only LAN discovery resolver for the ZCR521 bridge.
#
# Selects the Windows source address that the bridge, Feed, and MemBridge must
# use for a phone that is reached over the ordinary LAN instead of the phone
# SoftAP. The phone address is always explicit (ZCR521_LAN_HOST): this resolver
# never guesses a peer and never assumes the phone is the default gateway.
#
# Route proof: Find-NetRoute must resolve the target and report the interface
# index and source address that Windows actually selects for that flow. On-link
# (same-prefix) reachability is required unless -AllowRouted is given, so a VPN
# route or an unexpected multi-homed default route cannot silently capture the
# link.
#
# This resolver never configures Windows IP addresses, routes, adapters, or
# firewall state. It reads current network state only and fails closed by
# reporting the failed invariant as JSON.

param(
    [ValidateSet('resolve', 'selftest')]
    [string]$Command = 'resolve',
    [Alias('Host')]
    [string]$LanHost = '',
    [string]$Source = '',
    [switch]$AllowRouted,
    [ValidateRange(1, 10)]
    [int]$ResolveAttempts = 4
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Test-PrivateUnicastIpv4 {
    param([Parameter(Mandatory)][AllowEmptyString()][string]$Value)

    $ip = [System.Net.IPAddress]::None
    if (-not [System.Net.IPAddress]::TryParse($Value, [ref]$ip) -or $null -eq $ip) {
        return $false
    }
    if ($ip.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork) {
        return $false
    }
    $bytes = $ip.GetAddressBytes()
    # Reject unspecified, loopback and multicast by byte inspection so the
    # resolver does not depend on .NET member availability per runtime.
    if ($bytes[0] -eq 0) { return $false }
    if ($bytes[0] -eq 127) { return $false }
    if ($bytes[0] -ge 224) { return $false }
    if ($bytes[0] -eq 10) { return $true }
    if ($bytes[0] -eq 172 -and $bytes[1] -ge 16 -and $bytes[1] -le 31) { return $true }
    if ($bytes[0] -eq 192 -and $bytes[1] -eq 168) { return $true }
    return $false
}

function Test-ApipaIpv4 {
    param([Parameter(Mandatory)][AllowEmptyString()][string]$Value)

    return $Value -like '169.254.*'
}

function Test-Ipv4InPrefix {
    param(
        [Parameter(Mandatory)][string]$Address,
        [Parameter(Mandatory)][string]$Prefix
    )

    $parts = $Prefix -split '/'
    if ($parts.Count -ne 2) { return $false }
    $prefixIp = [System.Net.IPAddress]::None
    $prefixLength = 0
    if (-not [System.Net.IPAddress]::TryParse($parts[0], [ref]$prefixIp) -or
        -not [int]::TryParse($parts[1], [ref]$prefixLength) -or
        $prefixLength -lt 0 -or $prefixLength -gt 32) {
        return $false
    }
    $candidate = [System.Net.IPAddress]::None
    if (-not [System.Net.IPAddress]::TryParse($Address, [ref]$candidate)) {
        return $false
    }
    if ($candidate.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork -or
        $prefixIp.AddressFamily -ne [System.Net.Sockets.AddressFamily]::InterNetwork) {
        return $false
    }
    $candidateBytes = $candidate.GetAddressBytes()
    $prefixBytes = $prefixIp.GetAddressBytes()
    $candidateValue = ([uint64]$candidateBytes[0] -shl 24) -bor
        ([uint64]$candidateBytes[1] -shl 16) -bor
        ([uint64]$candidateBytes[2] -shl 8) -bor [uint64]$candidateBytes[3]
    $prefixValue = ([uint64]$prefixBytes[0] -shl 24) -bor
        ([uint64]$prefixBytes[1] -shl 16) -bor
        ([uint64]$prefixBytes[2] -shl 8) -bor [uint64]$prefixBytes[3]
    if ($prefixLength -eq 0) { return $true }
    $maskBits = ('1' * $prefixLength) + ('0' * (32 - $prefixLength))
    $mask = [Convert]::ToUInt64($maskBits, 2)
    return ($candidateValue -band $mask) -eq ($prefixValue -band $mask)
}

function Get-RouteValue {
    param(
        [Parameter(Mandatory)][object]$Entry,
        [Parameter(Mandatory)][string]$Name,
        [object]$Default = $null
    )

    $properties = $Entry.PSObject.Properties
    if ($null -eq $properties[$Name]) { return $Default }
    return $properties[$Name].Value
}

function Select-LanRouteEntry {
    param(
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$Entries,
        [Parameter(Mandatory)][string]$TargetHost,
        [bool]$AllowRoutedTarget = $false
    )

    if ($Entries.Count -lt 1) {
        throw "LAN route proof failed: no route to $TargetHost"
    }
    $onLink = @($Entries | Where-Object {
        $nextHop = [string](Get-RouteValue -Entry $_ -Name 'NextHop' -Default '')
        $prefix = [string](Get-RouteValue -Entry $_ -Name 'DestinationPrefix' -Default '')
        $nextHop -eq '0.0.0.0' -and
        $prefix -and
        (Test-Ipv4InPrefix -Address $TargetHost -Prefix $prefix)
    })
    if ($onLink.Count -ge 2) {
        $distinct = @($onLink | ForEach-Object {
            [string](Get-RouteValue -Entry $_ -Name 'DestinationPrefix' -Default '')
        } | Select-Object -Unique)
        if ($distinct.Count -gt 1) {
            throw "LAN route proof failed: ambiguous on-link routes to ${TargetHost}: $($distinct -join ', ')"
        }
    }
    if ($onLink.Count -ge 1) {
        return [ordered]@{ entry = $onLink[0]; on_link = $true }
    }
    $routed = @($Entries | Where-Object {
        $nextHop = [string](Get-RouteValue -Entry $_ -Name 'NextHop' -Default '')
        $nextHop -and $nextHop -ne '0.0.0.0'
    })
    if ($routed.Count -lt 1) {
        throw "LAN route proof failed: $TargetHost is neither on-link nor routed through a next hop"
    }
    if (-not $AllowRoutedTarget) {
        throw "LAN route proof failed: $TargetHost is not on-link for this host; pass -AllowRouted to accept a routed LAN"
    }
    return [ordered]@{ entry = $routed[0]; on_link = $false }
}

function Select-LanSourceAddress {
    param(
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$Addresses,
        [string]$PinnedSource = ''
    )

    $candidates = @($Addresses | Where-Object {
        [string]$_.AddressFamily -eq 'IPv4' -and
        -not (Test-ApipaIpv4 ([string]$_.IPAddress)) -and
        (Test-PrivateUnicastIpv4 ([string]$_.IPAddress)) -and
        [string]$_.AddressState -eq 'Preferred' -and
        -not [bool]$_.SkipAsSource
    })
    if ($PinnedSource) {
        $pinned = @($candidates | Where-Object { [string]$_.IPAddress -eq $PinnedSource })
        if ($pinned.Count -ne 1) {
            throw "LAN discovery cannot use source $PinnedSource on the selected interface; found $($pinned.Count) Preferred private candidates"
        }
        return $pinned[0]
    }
    if ($candidates.Count -ne 1) {
        throw "LAN discovery requires exactly one Preferred private IPv4 source address on the selected interface; found $($candidates.Count)"
    }
    return $candidates[0]
}

function Resolve-LanDiscovery {
    param(
        [Parameter(Mandatory)][string]$TargetHost,
        [string]$PinnedSource = '',
        [bool]$AllowRoutedTarget = $false
    )

    if (-not (Test-PrivateUnicastIpv4 $TargetHost)) {
        throw "LAN target $TargetHost is not a private unicast IPv4 address"
    }
    try {
        $entries = @(Find-NetRoute -RemoteIPAddress $TargetHost -ErrorAction Stop)
    } catch {
        throw "LAN route proof failed: Find-NetRoute could not resolve $TargetHost"
    }
    $selection = Select-LanRouteEntry -Entries $entries -TargetHost $TargetHost `
        -AllowRoutedTarget $AllowRoutedTarget
    $selected = $selection.entry
    $ifindex = [int](Get-RouteValue -Entry $selected -Name 'InterfaceIndex' -Default 0)
    if ($ifindex -le 0) {
        throw "LAN route proof failed: route to $TargetHost has no interface index"
    }
    $adapter = Get-NetAdapter -InterfaceIndex $ifindex -ErrorAction SilentlyContinue
    if ($null -eq $adapter) {
        throw "LAN route proof failed: interface index $ifindex is not a Windows adapter"
    }
    $addresses = @(Get-NetIPAddress -InterfaceIndex $ifindex -AddressFamily IPv4 `
        -PolicyStore ActiveStore -ErrorAction SilentlyContinue)
    $sourceAddress = Select-LanSourceAddress -Addresses $addresses -PinnedSource $PinnedSource
    $source = [string]$sourceAddress.IPAddress
    $prefixLength = [int]$sourceAddress.PrefixLength

    # The address the route selects must be the address this resolver reports;
    # otherwise the bridge would advertise a link the OS does not use.
    $boundSource = [string](Get-RouteValue -Entry $selected -Name 'IPAddress' -Default '')
    if ($boundSource -and $boundSource -ne $source) {
        throw "LAN route proof failed: route to $TargetHost selects source $boundSource, expected $source"
    }
    if ([bool]$selection.on_link -and
        -not (Test-Ipv4InPrefix -Address $TargetHost -Prefix "$source/$prefixLength")) {
        throw "LAN route proof failed: on-link route to $TargetHost does not match source prefix $source/$prefixLength"
    }

    return [ordered]@{
        schema          = 1
        ok              = $true
        transport       = 'lan'
        host            = $TargetHost
        source          = $source
        adapter         = [string]$adapter.InterfaceDescription
        interface_guid  = [string]$adapter.InterfaceGuid
        ifindex         = $ifindex
        prefix_length   = $prefixLength
        on_link         = [bool]$selection.on_link
        resolved_at_utc = [DateTime]::UtcNow.ToString('o')
    }
}

function Invoke-Resolve {
    $lastError = ''
    for ($attempt = 1; $attempt -le $ResolveAttempts; $attempt++) {
        try {
            $result = Resolve-LanDiscovery -TargetHost $LanHost -PinnedSource $Source `
                -AllowRoutedTarget ([bool]$AllowRouted)
            Write-Output ($result | ConvertTo-Json -Compress)
            exit 0
        } catch {
            $lastError = [string]$_.Exception.Message
            $transient = $lastError -match 'could not resolve|no route to|neither on-link nor routed'
            if (-not $transient -or $attempt -eq $ResolveAttempts) {
                break
            }
            $delayMs = [int][Math]::Min(2000, 250 * [Math]::Pow(2, $attempt - 1))
            Start-Sleep -Milliseconds $delayMs
        }
    }
    $failure = [ordered]@{
        schema    = 1
        ok        = $false
        transport = 'lan'
        reason    = $lastError
    }
    Write-Output ($failure | ConvertTo-Json -Compress)
    exit 1
}

function Invoke-SelfTest {
    # Offline logic checks with synthetic objects; no live network state is
    # touched and no adapter, route, or firewall setting is read or written.
    if (-not (Test-PrivateUnicastIpv4 '192.168.50.23') -or
        -not (Test-PrivateUnicastIpv4 '10.99.132.135') -or
        -not (Test-PrivateUnicastIpv4 '172.20.10.1') -or
        (Test-PrivateUnicastIpv4 '8.8.8.8') -or
        (Test-PrivateUnicastIpv4 '169.254.10.9') -or
        (Test-PrivateUnicastIpv4 '127.0.0.1') -or
        (Test-PrivateUnicastIpv4 '224.0.0.1') -or
        (Test-PrivateUnicastIpv4 '0.0.0.0') -or
        (Test-PrivateUnicastIpv4 '') -or
        (Test-PrivateUnicastIpv4 'not-an-ip')) {
        throw 'private unicast classification selftest failed'
    }
    if (-not (Test-ApipaIpv4 '169.254.10.9') -or (Test-ApipaIpv4 '192.168.50.10')) {
        throw 'APIPA classification selftest failed'
    }
    if (-not (Test-Ipv4InPrefix -Address '192.168.50.23' -Prefix '192.168.50.0/24') -or
        -not (Test-Ipv4InPrefix -Address '192.168.50.23' -Prefix '192.168.50.23/32') -or
        (Test-Ipv4InPrefix -Address '192.168.51.23' -Prefix '192.168.50.0/24') -or
        (Test-Ipv4InPrefix -Address '192.168.50.23' -Prefix 'garbage') -or
        (Test-Ipv4InPrefix -Address '192.168.50.23' -Prefix '192.168.50.0/33')) {
        throw 'prefix containment selftest failed'
    }

    $onLinkRoute = [pscustomobject]@{
        InterfaceIndex = 12; NextHop = '0.0.0.0'
        DestinationPrefix = '192.168.50.0/24'; IPAddress = '192.168.50.10'
    }
    $defaultRoute = [pscustomobject]@{
        InterfaceIndex = 9; NextHop = '10.0.0.1'
        DestinationPrefix = '0.0.0.0/0'; IPAddress = '10.0.0.50'
    }
    $unrelatedRoute = [pscustomobject]@{
        InterfaceIndex = 7; NextHop = '0.0.0.0'
        DestinationPrefix = '192.168.70.0/24'; IPAddress = '192.168.70.5'
    }

    $picked = Select-LanRouteEntry -Entries @($onLinkRoute) -TargetHost '192.168.50.23'
    if (-not [bool]$picked.on_link -or [int]$picked.entry.InterfaceIndex -ne 12) {
        throw 'on-link route selection selftest failed'
    }
    $picked = Select-LanRouteEntry -Entries @($defaultRoute, $onLinkRoute) -TargetHost '192.168.50.23'
    if (-not [bool]$picked.on_link -or [int]$picked.entry.InterfaceIndex -ne 12) {
        throw 'on-link route precedence selftest failed'
    }
    try {
        Select-LanRouteEntry -Entries @($defaultRoute) -TargetHost '192.168.50.23' | Out-Null
        throw 'routed target was accepted without -AllowRouted'
    } catch {
        if ($_.Exception.Message -notmatch 'not on-link') { throw }
    }
    $picked = Select-LanRouteEntry -Entries @($defaultRoute) -TargetHost '192.168.50.23' -AllowRoutedTarget $true
    if ([bool]$picked.on_link -or [int]$picked.entry.InterfaceIndex -ne 9) {
        throw 'routed fallback selftest failed'
    }
    try {
        Select-LanRouteEntry -Entries @($unrelatedRoute) -TargetHost '192.168.50.23' | Out-Null
        throw 'unrelated route was accepted'
    } catch {
        if ($_.Exception.Message -notmatch 'neither on-link nor routed') { throw }
    }
    try {
        Select-LanRouteEntry -Entries @() -TargetHost '192.168.50.23' | Out-Null
        throw 'empty route table was accepted'
    } catch {
        if ($_.Exception.Message -notmatch 'no route to') { throw }
    }

    $goodAddress = [pscustomobject]@{
        IPAddress = '192.168.50.10'; AddressFamily = 'IPv4'
        AddressState = 'Preferred'; SkipAsSource = $false; PrefixLength = 24
    }
    $secondAddress = [pscustomobject]@{
        IPAddress = '192.168.50.11'; AddressFamily = 'IPv4'
        AddressState = 'Preferred'; SkipAsSource = $false; PrefixLength = 24
    }
    $apipaAddress = [pscustomobject]@{
        IPAddress = '169.254.10.9'; AddressFamily = 'IPv4'
        AddressState = 'Preferred'; SkipAsSource = $false; PrefixLength = 16
    }
    if ([string](Select-LanSourceAddress -Addresses @($goodAddress)).IPAddress -ne '192.168.50.10') {
        throw 'source address selection selftest failed'
    }
    if ([string](Select-LanSourceAddress -Addresses @($goodAddress, $secondAddress) `
            -PinnedSource '192.168.50.11').IPAddress -ne '192.168.50.11') {
        throw 'pinned source selection selftest failed'
    }
    foreach ($badSet in @(
        @(),
        @($apipaAddress),
        @($goodAddress, $secondAddress),
        @([pscustomobject]@{
            IPAddress = '8.8.8.8'; AddressFamily = 'IPv4'
            AddressState = 'Preferred'; SkipAsSource = $false; PrefixLength = 24
        })
    )) {
        try {
            Select-LanSourceAddress -Addresses $badSet | Out-Null
            throw 'ambiguous or invalid source set was accepted'
        } catch {
            if ($_.Exception.Message -notmatch 'exactly one Preferred private IPv4 source address') { throw }
        }
    }
    try {
        Select-LanSourceAddress -Addresses @($goodAddress, $secondAddress) -PinnedSource '192.168.50.99' | Out-Null
        throw 'unassigned pinned source was accepted'
    } catch {
        if ($_.Exception.Message -notmatch 'cannot use source') { throw }
    }

    Write-Output 'lan-discovery selftest: ok'
    exit 0
}

switch ($Command) {
    'resolve' { Invoke-Resolve }
    'selftest' { Invoke-SelfTest }
}
