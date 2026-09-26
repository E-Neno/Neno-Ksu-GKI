# Read-only SoftAP discovery resolver.
#
# Finds the Windows Wi-Fi adapter connected to the configured SoftAP SSID,
# resolves the phone endpoint (IPv4 default gateway) and the PC source
# address, and proves the route to the gateway uses the same interface and
# source address. Fails closed and reports the failed invariant as JSON.
#
# This resolver never configures Windows IP addresses, routes, adapters,
# hotspot state, or firewall state. It only reads current network state.

param(
    [ValidateSet('resolve', 'selftest', 'active')]
    [string]$Command = 'resolve',
    [string]$ProfilePath = (Join-Path $PSScriptRoot 'membridge-transport-profile.json'),
    [string]$Ssid = '',
    [string]$ActivePath = '',
    [ValidateRange(1, 10)]
    [int]$ResolveAttempts = 4,
    [ValidateRange(5, 86400)]
    [int]$MaxAgeSeconds = 600
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

function Read-TransportProfile {
    param([Parameter(Mandatory)][string]$Path)

    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "transport profile is missing: $Path"
    }
    try {
        $profile = Get-Content -Raw -LiteralPath $Path | ConvertFrom-Json
    } catch {
        throw "transport profile is not valid JSON: $Path"
    }
    if ([string]$profile.schema -ne 'dfm.transport/1') {
        throw "transport profile schema must be dfm.transport/1: $Path"
    }
    if ([string]$profile.mode -notin @('softap', 'lan')) {
        throw 'transport profile mode must be softap or lan'
    }
    foreach ($name in @('membridge', 'overlay')) {
        $value = $profile.ports.$name
        if ($null -eq $value) {
            throw "transport profile is missing ports.$name"
        }
        $port = 0
        if (-not [int]::TryParse([string]$value, [ref]$port) -or $port -lt 1 -or $port -gt 65535) {
            throw "transport profile ports.$name must be a valid TCP port"
        }
    }
    if ([int]$profile.ports.membridge -ne 27443 -or
        [int]$profile.ports.overlay -ne 27078) {
        throw 'transport profile ports must keep the MemBridge/Overlay product contract'
    }
    $ssidValue = [string]$profile.softap.ssid
    if (-not $ssidValue) {
        throw 'transport profile is missing softap.ssid'
    }
    return $profile
}

function Test-PrivateUnicastIpv4 {
    param([Parameter(Mandatory)][string]$Value)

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
    param([Parameter(Mandatory)][string]$Value)

    return $Value -like '169.254.*'
}

function Normalize-Ssid {
    param([Parameter(Mandatory)][string]$Value)

    # netsh and the connection-profile provider can disagree on trailing
    # whitespace while the adapter is reconnecting. Preserve SSID case and
    # content; only remove presentation whitespace at the boundaries.
    return $Value.Trim()
}

function Test-ExactSsid {
    param(
        [Parameter(Mandatory)][string]$Observed,
        [Parameter(Mandatory)][string]$Expected
    )

    return [string]::Equals((Normalize-Ssid $Observed), (Normalize-Ssid $Expected), [StringComparison]::Ordinal)
}

function Test-ConnectionProfileSsid {
    param(
        [Parameter(Mandatory)][string]$ProfileName,
        [Parameter(Mandatory)][string]$Expected
    )

    $profile = Normalize-Ssid $ProfileName
    $expectedSsid = Normalize-Ssid $Expected
    if ([string]::Equals($profile, $expectedSsid, [StringComparison]::OrdinalIgnoreCase)) {
        return $true
    }
    # Windows may append a numeric discriminator when it creates a duplicate
    # network profile (for example, "SSID 15"). This is only a fallback for
    # joining an already-connected profile to its Wi-Fi adapter; netsh's exact
    # SSID remains authoritative whenever it is available.
    return $profile -match ('^{0}\s+\d+$' -f [regex]::Escape($expectedSsid))
}

function Test-ConnectedWifiAdapter {
    param([Parameter(Mandatory)]$Adapter)

    $mediaType = [string]$Adapter.PhysicalMediaType
    $status = [string]$Adapter.Status
    $state = [string]$Adapter.MediaConnectionState
    return (
        $mediaType -eq 'Native 802.11' -and
        $status -eq 'Up' -and
        ($state -eq 'Connected' -or $Adapter.MediaConnectionState -eq 1)
    )
}

function Get-NativeWifiAdapters {
    return @(Get-NetAdapter -ErrorAction SilentlyContinue | Where-Object {
        Test-ConnectedWifiAdapter -Adapter $_
    })
}

function Get-WlanSsidMap {
    # Maps adapter InterfaceGuid -> connected SSID using the read-only
    # `netsh wlan show interfaces` report. Block fields are parsed by their
    # invariant labels (Name/GUID/State/SSID); the GUID join keeps the
    # resolver independent of adapter display names.
    $output = @(netsh wlan show interfaces 2>$null)
    $map = @{}
    $guid = $null
    $ssid = $null
    $state = $null
    $flushBlock = {
        if ($guid -and $ssid -and $state -eq 'connected') {
            $map[[string]$guid.Trim().Trim('{', '}').ToLowerInvariant()] = Normalize-Ssid $ssid
        }
        $guid = $null
        $ssid = $null
        $state = $null
    }
    foreach ($line in $output) {
        if ($line -match '^\s*GUID\s*:\s*(\S+)\s*$') {
            . $flushBlock
            $guid = $Matches[1]
            continue
        }
        if ($line -match '^\s*SSID\s*:\s*(.+?)\s*$') {
            $ssid = $Matches[1]
            continue
        }
        if ($line -match '^\s*State\s*:\s*(\S+)\s*$') {
            $state = $Matches[1]
            continue
        }
    }
    . $flushBlock
    return $map
}

function Select-SoftApAdapter {
    param(
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$Adapters,
        [Parameter(Mandatory)][System.Collections.IDictionary]$SsidMap,
        [Parameter(Mandatory)][string]$ExpectedSsid
    )

    $candidates = @()
    foreach ($adapter in $Adapters) {
        $key = [string]$adapter.InterfaceGuid
        $key = $key.Trim().Trim('{', '}').ToLowerInvariant()
        if (-not $SsidMap.Contains($key)) {
            continue
        }
        $observed = $SsidMap[$key]
        if (Test-ExactSsid -Observed ([string]$observed) -Expected $ExpectedSsid) {
            $candidates += $adapter
        }
    }
    if ($candidates.Count -ne 1) {
        throw "SoftAP discovery requires exactly one connected Wi-Fi adapter on SSID '$ExpectedSsid'; found $($candidates.Count)"
    }
    return $candidates[0]
}

function Select-SoftApSourceAddress {
    param([Parameter(Mandatory)][AllowEmptyCollection()][object[]]$Addresses)

    $candidates = @($Addresses | Where-Object {
        [string]$_.AddressFamily -eq 'IPv4' -and
        -not (Test-ApipaIpv4 ([string]$_.IPAddress)) -and
        (Test-PrivateUnicastIpv4 ([string]$_.IPAddress)) -and
        [string]$_.AddressState -eq 'Preferred' -and
        -not [bool]$_.SkipAsSource
    })
    if ($candidates.Count -ne 1) {
        throw "SoftAP discovery requires exactly one Preferred private IPv4 source address; found $($candidates.Count)"
    }
    return $candidates[0]
}

function Select-SoftApDefaultGateway {
    param([Parameter(Mandatory)][AllowEmptyCollection()][object[]]$Routes)

    $defaults = @($Routes | Where-Object {
        [string]$_.DestinationPrefix -eq '0.0.0.0/0' -and
        [string]$_.NextHop -and [string]$_.NextHop -ne '0.0.0.0'
    })
    if ($defaults.Count -lt 1) {
        throw 'SoftAP discovery found no IPv4 default gateway on the SoftAP adapter'
    }
    $unique = @($defaults | ForEach-Object { [string]$_.NextHop } | Select-Object -Unique)
    if ($unique.Count -ne 1) {
        throw "SoftAP discovery found ambiguous overlapping default routes: $($unique -join ', ')"
    }
    if (-not (Test-PrivateUnicastIpv4 $unique[0])) {
        throw "SoftAP default gateway $($unique[0]) is not a private unicast IPv4 address"
    }
    return $unique[0]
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

function Test-SoftApRouteProof {
    param(
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$DefaultEntries,
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$BoundEntries,
        [Parameter(Mandatory)][int]$InterfaceIndex,
        [Parameter(Mandatory)][string]$Gateway,
        [Parameter(Mandatory)][string]$Source
    )

    if ($DefaultEntries.Count -lt 1 -or $BoundEntries.Count -lt 1) {
        throw 'SoftAP route proof failed: no route to the discovered gateway'
    }
    foreach ($entry in ($DefaultEntries + $BoundEntries)) {
        $properties = $entry.PSObject.Properties
        if ($null -eq $properties['InterfaceIndex']) {
            continue
        }
        if ([int]$entry.InterfaceIndex -ne $InterfaceIndex) {
            throw "SoftAP route proof failed: route to $Gateway uses interface index $($entry.InterfaceIndex), expected $InterfaceIndex"
        }
        if ($null -ne $properties['NextHop'] -and
            [string]$entry.NextHop -ne '0.0.0.0' -and
            [string]$entry.NextHop -ne $Gateway) {
            throw "SoftAP route proof failed: route to $Gateway uses next hop $($entry.NextHop)"
        }
    }
    $routeProven = $false
    foreach ($entry in $DefaultEntries) {
        $properties = $entry.PSObject.Properties
        if ($null -eq $properties['NextHop'] -or
            $null -eq $properties['InterfaceIndex'] -or
            $null -eq $properties['DestinationPrefix']) {
            continue
        }
        if ([int]$entry.InterfaceIndex -ne $InterfaceIndex) {
            continue
        }
        $nextHop = [string]$entry.NextHop
        if ($nextHop -eq $Gateway) {
            $routeProven = $true
            break
        }
        if ($nextHop -eq '0.0.0.0' -and
            (Test-Ipv4InPrefix -Address $Gateway -Prefix ([string]$entry.DestinationPrefix))) {
            # On-link connected route: the gateway is reached directly through
            # this interface prefix.
            $routeProven = $true
            break
        }
    }
    if (-not $routeProven) {
        throw "SoftAP route proof failed: no winning route to $Gateway on interface index $InterfaceIndex"
    }
    $sourceFound = $false
    foreach ($entry in $BoundEntries) {
        $properties = $entry.PSObject.Properties
        if ($null -ne $properties['IPAddress'] -and [string]$entry.IPAddress -eq $Source) {
            $sourceFound = $true
        }
    }
    if (-not $sourceFound) {
        throw "SoftAP route proof failed: the bound route to $Gateway does not select source $Source"
    }
    return $true
}

function Resolve-SoftApDiscovery {
    param([Parameter(Mandatory)][string]$ExpectedSsid)

    $adapters = @(Get-NativeWifiAdapters)
    $ssidMap = Get-WlanSsidMap
    # During Wi-Fi reconnect, netsh can briefly publish an empty SSID block
    # even though the network profile and adapter are already connected. Use
    # that profile only to restore the GUID join; the normal adapter, address,
    # and route proofs below still apply.
    $profileAdapters = @(
        Get-NetConnectionProfile -ErrorAction SilentlyContinue |
            Where-Object { Test-ConnectionProfileSsid -ProfileName ([string]$_.Name) -Expected $ExpectedSsid } |
            ForEach-Object {
                Get-NetAdapter -InterfaceIndex ([int]$_.InterfaceIndex) -ErrorAction SilentlyContinue
            } |
            Where-Object {
                Test-ConnectedWifiAdapter -Adapter $_
            }
    )
    foreach ($profileAdapter in $profileAdapters) {
        $key = ([string]$profileAdapter.InterfaceGuid).Trim().Trim('{', '}').ToLowerInvariant()
        if (-not $ssidMap.Contains($key)) {
            $ssidMap[$key] = $ExpectedSsid
        }
        if (-not (@($adapters | Where-Object {
                ([string]$_.InterfaceGuid).Trim().Trim('{', '}').ToLowerInvariant() -eq $key
            }).Count)) {
            $adapters += $profileAdapter
        }
    }
    $adapter = Select-SoftApAdapter -Adapters $adapters `
        -SsidMap $ssidMap -ExpectedSsid $ExpectedSsid
    $ifindex = [int]$adapter.ifIndex
    $addresses = @(Get-NetIPAddress -InterfaceIndex $ifindex -AddressFamily IPv4 `
        -PolicyStore ActiveStore -ErrorAction SilentlyContinue)
    $sourceAddress = Select-SoftApSourceAddress -Addresses $addresses
    $source = [string]$sourceAddress.IPAddress
    $routes = @(Get-NetRoute -InterfaceIndex $ifindex -PolicyStore ActiveStore `
        -ErrorAction SilentlyContinue)
    $gateway = Select-SoftApDefaultGateway -Routes $routes
    try {
        $defaultEntries = @(Find-NetRoute -RemoteIPAddress $gateway -ErrorAction Stop)
        $boundEntries = @(Find-NetRoute -RemoteIPAddress $gateway -LocalIPAddress $source -ErrorAction Stop)
    } catch {
        throw "SoftAP route proof failed: Find-NetRoute could not resolve $gateway"
    }
    Test-SoftApRouteProof -DefaultEntries $defaultEntries -BoundEntries $boundEntries `
        -InterfaceIndex $ifindex -Gateway $gateway -Source $source | Out-Null
    return [ordered]@{
        schema = 1
        ok = $true
        transport = 'softap'
        ssid = $ExpectedSsid
        adapter = [string]$adapter.InterfaceDescription
        interface_guid = [string]$adapter.InterfaceGuid
        ifindex = $ifindex
        gateway = $gateway
        source = $source
        prefix_length = [int]$sourceAddress.PrefixLength
    }
}

function Get-RecordString {
    param([Parameter(Mandatory)]$Record, [Parameter(Mandatory)][string]$Name)

    $properties = $Record.PSObject.Properties
    if ($null -eq $properties[$Name]) {
        return ''
    }
    return [string]$Record.$Name
}

function Get-RecordInt {
    param([Parameter(Mandatory)]$Record, [Parameter(Mandatory)][string]$Name)

    $value = Get-RecordString -Record $Record -Name $Name
    $result = 0
    if (-not [int]::TryParse($value, [ref]$result)) {
        return 0
    }
    return $result
}

function Test-SoftApActiveRecord {
    # Pure structural validation of the lifecycle's SoftAP active record
    # (membridge-lifecycle.ps1 Write-SoftApActiveRecord). The record is
    # the single structured discovery result reused by the launcher and
    # WinUI; anything incomplete or non-private is rejected fail-closed.
    param([Parameter(Mandatory)]$Record)

    if ([string]$Record.schema -ne '1') {
        throw 'active record schema must be 1'
    }
    if ((Get-RecordString -Record $Record -Name 'transport') -ne 'softap') {
        throw 'active record transport must be softap'
    }
    foreach ($field in @('ssid', 'adapter', 'interface_guid', 'gateway', 'source')) {
        if (-not (Get-RecordString -Record $Record -Name $field)) {
            throw "active record is missing $field"
        }
    }
    $ifindex = Get-RecordInt -Record $Record -Name 'ifindex'
    if ($ifindex -le 0) {
        throw 'active record ifindex must be positive'
    }
    $prefixLength = Get-RecordInt -Record $Record -Name 'prefix_length'
    if ($prefixLength -lt 1 -or $prefixLength -gt 32) {
        throw 'active record prefix_length must be between 1 and 32'
    }
    $gateway = Get-RecordString -Record $Record -Name 'gateway'
    $source = Get-RecordString -Record $Record -Name 'source'
    if (-not (Test-PrivateUnicastIpv4 $gateway)) {
        throw "active record gateway $gateway is not a private unicast IPv4 address"
    }
    if (-not (Test-PrivateUnicastIpv4 $source)) {
        throw "active record source $source is not a private unicast IPv4 address"
    }
    if (Test-ApipaIpv4 $gateway) {
        throw "active record gateway $gateway is an APIPA address"
    }
    if (Test-ApipaIpv4 $source) {
        throw "active record source $source is an APIPA address"
    }
    if ($gateway -eq $source) {
        throw 'active record gateway and source must differ'
    }
    return $true
}

function Read-SoftApActiveFile {
    # Reads and validates the lifecycle's active record file. Fails
    # closed on a missing file, reparse point, malformed JSON, stale
    # write time or any contract violation.
    param(
        [Parameter(Mandatory)][string]$Path,
        [Parameter(Mandatory)][int]$MaxAge
    )

    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "active record is missing: $Path"
    }
    $item = Get-Item -LiteralPath $Path
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "active record must not be a reparse point: $Path"
    }
    $ageSeconds = ([DateTime]::UtcNow - $item.LastWriteTimeUtc).TotalSeconds
    if ($ageSeconds -gt $MaxAge) {
        throw ("active record is stale: written {0:N0} seconds ago, limit {1}" -f $ageSeconds, $MaxAge)
    }
    try {
        $record = Get-Content -Raw -LiteralPath $Path | ConvertFrom-Json
    } catch {
        throw "active record is not valid JSON: $Path"
    }
    Test-SoftApActiveRecord -Record $record | Out-Null
    return $record
}

function Test-SoftApRecordLiveConsistency {
    # Read-only post-connect proof that the interface/source recorded at
    # discovery time are still current. Guards against DHCP renewal or an
    # adapter change between lifecycle connect and Feed construction.
    param([Parameter(Mandatory)]$Record)

    $ifindex = Get-RecordInt -Record $Record -Name 'ifindex'
    $source = Get-RecordString -Record $Record -Name 'source'
    $addresses = @(Get-NetIPAddress -InterfaceIndex $ifindex -AddressFamily IPv4 `
        -PolicyStore ActiveStore -ErrorAction SilentlyContinue)
    $match = @($addresses | Where-Object {
        [string]$_.IPAddress -eq $source -and
        [string]$_.AddressState -eq 'Preferred' -and
        -not [bool]$_.SkipAsSource
    })
    if ($match.Count -ne 1) {
        throw "active record consistency failed: source $source is no longer the Preferred address on interface index $ifindex"
    }
    return $true
}

function Invoke-Active {
    $path = $ActivePath
    if (-not $path) {
        $path = Join-Path (Join-Path $env:LOCALAPPDATA 'Neno\MemBridge') 'softap\active.json'
    }
    try {
        $record = Read-SoftApActiveFile -Path $path -MaxAge $MaxAgeSeconds
        Test-SoftApRecordLiveConsistency -Record $record | Out-Null
        $json = [ordered]@{
            schema = 1
            ok = $true
            transport = 'softap'
            ssid = (Get-RecordString -Record $record -Name 'ssid')
            adapter = (Get-RecordString -Record $record -Name 'adapter')
            interface_guid = (Get-RecordString -Record $record -Name 'interface_guid')
            ifindex = (Get-RecordInt -Record $record -Name 'ifindex')
            gateway = (Get-RecordString -Record $record -Name 'gateway')
            source = (Get-RecordString -Record $record -Name 'source')
            prefix_length = (Get-RecordInt -Record $record -Name 'prefix_length')
            connected_at_utc = (Get-RecordString -Record $record -Name 'connected_at_utc')
        }
        Write-Output ($json | ConvertTo-Json -Compress)
        exit 0
    } catch {
        $failure = [ordered]@{
            schema = 1
            ok = $false
            transport = 'softap'
            reason = [string]$_.Exception.Message
        }
        Write-Output ($failure | ConvertTo-Json -Compress)
        exit 1
    }
}

function Invoke-Resolve {
    $expectedSsid = $Ssid
    if (-not $expectedSsid) {
        $profile = Read-TransportProfile -Path $ProfilePath
        $expectedSsid = [string]$profile.softap.ssid
    }
    $lastError = ''
    for ($attempt = 1; $attempt -le $ResolveAttempts; $attempt++) {
        try {
            $result = Resolve-SoftApDiscovery -ExpectedSsid $expectedSsid
            $json = [ordered]@{
                schema = 1
                ok = $true
                transport = 'softap'
                ssid = [string]$result.ssid
                adapter = [string]$result.adapter
                interface_guid = [string]$result.interface_guid
                ifindex = [int]$result.ifindex
                gateway = [string]$result.gateway
                source = [string]$result.source
                prefix_length = [int]$result.prefix_length
            }
            Write-Output ($json | ConvertTo-Json -Compress)
            exit 0
        } catch {
            $lastError = [string]$_.Exception.Message
            $transient = $lastError -match 'exactly one connected Wi-Fi adapter|exactly one Preferred private IPv4|no IPv4 default gateway|route proof failed|could not resolve'
            if (-not $transient -or $attempt -eq $ResolveAttempts) {
                break
            }
            $delayMs = [int][Math]::Min(2000, 250 * [Math]::Pow(2, $attempt - 1))
            Start-Sleep -Milliseconds $delayMs
        }
    }
    $failure = [ordered]@{
        schema = 1
        ok = $false
        transport = 'softap'
        reason = $lastError
    }
    Write-Output ($failure | ConvertTo-Json -Compress)
    exit 1
}

function Invoke-SelfTest {
    # Offline logic checks with synthetic objects; no live network state is
    # touched here.
    if (-not (Test-PrivateUnicastIpv4 '10.99.132.135') -or
        -not (Test-PrivateUnicastIpv4 '10.98.106.111') -or
        -not (Test-PrivateUnicastIpv4 '192.168.42.1') -or
        -not (Test-PrivateUnicastIpv4 '172.20.10.1') -or
        (Test-PrivateUnicastIpv4 '8.8.8.8') -or
        (Test-PrivateUnicastIpv4 '169.254.10.9') -or
        (Test-PrivateUnicastIpv4 '127.0.0.1') -or
        (Test-PrivateUnicastIpv4 '224.0.0.1') -or
        (Test-PrivateUnicastIpv4 '0.0.0.0') -or
        (Test-PrivateUnicastIpv4 'not-an-ip')) {
        throw 'private unicast classification selftest failed'
    }
    if (-not (Test-ApipaIpv4 '169.254.10.9') -or (Test-ApipaIpv4 '10.0.0.9')) {
        throw 'APIPA classification selftest failed'
    }
    if ((Normalize-Ssid ' REDMI K80 Pro ') -cne 'REDMI K80 Pro' -or
        -not (Test-ExactSsid -Observed 'REDMI K80 Pro ' -Expected 'REDMI K80 Pro') -or
        (Test-ExactSsid -Observed 'redmi k80 pro' -Expected 'REDMI K80 Pro') -or
        -not (Test-ConnectionProfileSsid -ProfileName 'REDMI K80 Pro' -Expected 'REDMI K80 Pro') -or
        -not (Test-ConnectionProfileSsid -ProfileName 'REDMI K80 Pro 15' -Expected 'REDMI K80 Pro') -or
        (Test-ConnectionProfileSsid -ProfileName 'REDMI K80 Pro Office' -Expected 'REDMI K80 Pro')) {
        throw 'SSID normalization/profile fallback selftest failed'
    }
    if (-not (Test-Ipv4InPrefix -Address '10.67.232.35' -Prefix '10.67.232.0/24') -or
        -not (Test-Ipv4InPrefix -Address '192.168.42.1' -Prefix '192.168.42.0/30') -or
        (Test-Ipv4InPrefix -Address '10.67.233.35' -Prefix '10.67.232.0/24') -or
        (Test-Ipv4InPrefix -Address '11.0.0.1' -Prefix '10.0.0.0/8')) {
        throw 'prefix containment selftest failed'
    }
    if ((Test-Ipv4InPrefix -Address '10.67.232.35' -Prefix 'garbage') -or
        (Test-Ipv4InPrefix -Address '10.67.232.35' -Prefix '10.67.232.0/33') -or
        (Test-Ipv4InPrefix -Address 'not-an-ip' -Prefix '10.67.232.0/24')) {
        throw 'malformed prefix containment was accepted'
    }

    $ssidMap = @{}
    $ssidMap['guid-a'] = 'REDMI K80 Pro'
    $ssidMap['guid-b'] = 'OtherNetwork'
    $wifi = [pscustomobject]@{
        InterfaceGuid = 'guid-a'
        InterfaceDescription = 'MediaTek Wi-Fi 6E MT7922'
        ifIndex = 12
        PhysicalMediaType = 'Native 802.11'
        Status = 'Up'
        MediaConnectionState = 'Connected'
    }
    $selected = Select-SoftApAdapter -Adapters @($wifi) -SsidMap $ssidMap `
        -ExpectedSsid 'REDMI K80 Pro'
    if ([int]$selected.ifIndex -ne 12) {
        throw 'adapter selection selftest failed'
    }
    try {
        Select-SoftApAdapter -Adapters @($wifi) -SsidMap $ssidMap `
            -ExpectedSsid 'redmi k80 pro'
        throw 'case-sensitive SSID match was not enforced'
    } catch {
        if ($_.Exception.Message -notmatch 'exactly one connected Wi-Fi adapter') { throw }
    }
    $duplicate = [pscustomobject]@{
        InterfaceGuid = 'guid-a'
        InterfaceDescription = 'Second adapter'
        ifIndex = 13
    }
    try {
        Select-SoftApAdapter -Adapters @($wifi, $duplicate) -SsidMap $ssidMap `
            -ExpectedSsid 'REDMI K80 Pro'
        throw 'ambiguous adapters were accepted'
    } catch {
        if ($_.Exception.Message -notmatch 'exactly one') { throw }
    }

    $goodAddress = [pscustomobject]@{
        IPAddress = '10.99.132.90'
        AddressFamily = 'IPv4'
        AddressState = 'Preferred'
        SkipAsSource = $false
        PrefixLength = 24
    }
    $sourceCandidate = Select-SoftApSourceAddress -Addresses @($goodAddress)
    if ([string]$sourceCandidate.IPAddress -ne '10.99.132.90') {
        throw 'source address selection selftest failed'
    }
    foreach ($badSet in @(
        @(),
        @($goodAddress, [pscustomobject]@{
            IPAddress = '10.99.132.91'; AddressFamily = 'IPv4'
            AddressState = 'Preferred'; SkipAsSource = $false; PrefixLength = 24
        }),
        @([pscustomobject]@{
            IPAddress = '169.254.10.9'; AddressFamily = 'IPv4'
            AddressState = 'Preferred'; SkipAsSource = $false; PrefixLength = 16
        }),
        @([pscustomobject]@{
            IPAddress = '10.99.132.90'; AddressFamily = 'IPv4'
            AddressState = 'Deprecated'; SkipAsSource = $false; PrefixLength = 24
        }),
        @([pscustomobject]@{
            IPAddress = '10.99.132.90'; AddressFamily = 'IPv4'
            AddressState = 'Preferred'; SkipAsSource = $true; PrefixLength = 24
        }),
        @([pscustomobject]@{
            IPAddress = '8.8.8.8'; AddressFamily = 'IPv4'
            AddressState = 'Preferred'; SkipAsSource = $false; PrefixLength = 24
        })
    )) {
        try {
            Select-SoftApSourceAddress -Addresses $badSet
            throw 'invalid source address set was accepted'
        } catch {
            if ($_.Exception.Message -notmatch 'exactly one Preferred private IPv4' -and
                $_.Exception.Message -ne 'invalid source address set was accepted') { throw }
            if ($_.Exception.Message -eq 'invalid source address set was accepted') { throw }
        }
    }

    $gatewayRoute = [pscustomobject]@{
        DestinationPrefix = '0.0.0.0/0'
        InterfaceIndex = 12
        NextHop = '10.99.132.135'
    }
    if ((Select-SoftApDefaultGateway -Routes @($gatewayRoute)) -ne '10.99.132.135') {
        throw 'gateway selection selftest failed'
    }
    foreach ($badRoutes in @(
        @(),
        @([pscustomobject]@{ DestinationPrefix = '10.99.132.0/24'; InterfaceIndex = 12; NextHop = '0.0.0.0' }),
        @($gatewayRoute, [pscustomobject]@{
            DestinationPrefix = '0.0.0.0/0'; InterfaceIndex = 12; NextHop = '10.99.132.1'
        }),
        @([pscustomobject]@{ DestinationPrefix = '0.0.0.0/0'; InterfaceIndex = 12; NextHop = '8.8.8.8' })
    )) {
        try {
            Select-SoftApDefaultGateway -Routes $badRoutes
            throw 'invalid gateway route set was accepted'
        } catch {
            if ($_.Exception.Message -eq 'invalid gateway route set was accepted') { throw }
        }
    }

    $defaultEntry = [pscustomobject]@{
        DestinationPrefix = '0.0.0.0/0'
        InterfaceIndex = 12
        NextHop = '10.99.132.135'
    }
    $boundEntry = [pscustomobject]@{
        DestinationPrefix = '0.0.0.0/0'
        InterfaceIndex = 12
        NextHop = '10.99.132.135'
        IPAddress = '10.99.132.90'
    }
    if (-not (Test-SoftApRouteProof -DefaultEntries @($defaultEntry) `
            -BoundEntries @($boundEntry) -InterfaceIndex 12 `
            -Gateway '10.99.132.135' -Source '10.99.132.90')) {
        throw 'route proof selftest failed'
    }
    $wrongIf = [pscustomobject]@{
        DestinationPrefix = '0.0.0.0/0'
        InterfaceIndex = 99
        NextHop = '10.99.132.135'
    }
    try {
        Test-SoftApRouteProof -DefaultEntries @($wrongIf) -BoundEntries @($boundEntry) `
            -InterfaceIndex 12 -Gateway '10.99.132.135' -Source '10.99.132.90'
        throw 'foreign interface route proof was accepted'
    } catch {
        if ($_.Exception.Message -notmatch 'interface index') { throw }
    }
    $wrongSource = [pscustomobject]@{
        DestinationPrefix = '0.0.0.0/0'
        InterfaceIndex = 12
        NextHop = '10.99.132.135'
        IPAddress = '10.99.132.91'
    }
    try {
        Test-SoftApRouteProof -DefaultEntries @($defaultEntry) -BoundEntries @($wrongSource) `
            -InterfaceIndex 12 -Gateway '10.99.132.135' -Source '10.99.132.90'
        throw 'foreign source route proof was accepted'
    } catch {
        if ($_.Exception.Message -notmatch 'does not select source') { throw }
    }

    $tempProfile = Join-Path ([IO.Path]::GetTempPath()) `
        ('softap-profile-selftest-' + [Guid]::NewGuid().ToString('N') + '.json')
    try {
        Set-Content -LiteralPath $tempProfile -Value '{ "schema": "dfm.transport/1", "mode": "softap", "softap": { "ssid": "REDMI K80 Pro" }, "ports": { "membridge": 27443, "overlay": 27078 } }'
        $parsed = Read-TransportProfile -Path $tempProfile
        if ([string]$parsed.softap.ssid -ne 'REDMI K80 Pro' -or
            [int]$parsed.ports.membridge -ne 27443) {
            throw 'transport profile parse selftest failed'
        }
        Set-Content -LiteralPath $tempProfile -Value '{ "schema": "dfm.transport/1", "mode": "softap", "softap": { "ssid": "REDMI K80 Pro" }, "ports": { "membridge": 27999, "overlay": 27078 } }'
        try {
            Read-TransportProfile -Path $tempProfile
            throw 'transport profile with wrong product ports was accepted'
        } catch {
            if ($_.Exception.Message -notmatch 'product contract') { throw }
        }
        Set-Content -LiteralPath $tempProfile -Value '{ "schema": "other/2", "mode": "softap", "softap": { "ssid": "x" }, "ports": { "membridge": 27443, "overlay": 27078 } }'
        try {
            Read-TransportProfile -Path $tempProfile
            throw 'transport profile with foreign schema was accepted'
        } catch {
            if ($_.Exception.Message -notmatch 'schema') { throw }
        }
    } finally {
        Remove-Item -LiteralPath $tempProfile -ErrorAction SilentlyContinue
    }

    # Active-record reuse contract: the lifecycle's single discovery
    # result is validated fail-closed before the launcher/WinUI consume
    # it. Everything below is synthetic; no network state is touched.
    $tempActive = Join-Path ([IO.Path]::GetTempPath()) `
        ('softap-active-selftest-' + [Guid]::NewGuid().ToString('N') + '.json')
    try {
        $validRecord = [ordered]@{
            schema = 1
            transport = 'softap'
            ssid = 'REDMI K80 Pro'
            adapter = 'MediaTek Wi-Fi 6E MT7922'
            interface_guid = 'guid-selftest'
            ifindex = 12
            gateway = '10.99.132.135'
            source = '10.99.132.90'
            prefix_length = 24
            connected_at_utc = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
        }
        $writeRecord = {
            param($payload)
            Set-Content -LiteralPath $tempActive -Value (($payload | ConvertTo-Json -Depth 4) + "`n")
        }
        . $writeRecord $validRecord
        $parsedActive = Read-SoftApActiveFile -Path $tempActive -MaxAge 600
        if ((Get-RecordString -Record $parsedActive -Name 'gateway') -ne '10.99.132.135' -or
            (Get-RecordInt -Record $parsedActive -Name 'ifindex') -ne 12) {
            throw 'active record round trip selftest failed'
        }
        # Each case mutates a fresh clone of the valid record in exactly
        # one invalidating way; every case must be rejected fail-closed.
        $breakRecord = {
            param([scriptblock]$Mutation)
            $candidate = [ordered]@{}
            foreach ($key in @($validRecord.Keys)) {
                $candidate[$key] = $validRecord[$key]
            }
            . $Mutation $candidate
            try {
                Test-SoftApActiveRecord -Record ([pscustomobject]$candidate)
                throw 'invalid active record was accepted'
            } catch {
                if ($_.Exception.Message -eq 'invalid active record was accepted') { throw }
            }
        }
        . $breakRecord { param($record) $record.Remove('schema') }
        . $breakRecord { param($record) $record['schema'] = 2 }
        . $breakRecord { param($record) $record['transport'] = 'lan' }
        . $breakRecord { param($record) $record.Remove('ssid') }
        . $breakRecord { param($record) $record.Remove('adapter') }
        . $breakRecord { param($record) $record.Remove('interface_guid') }
        . $breakRecord { param($record) $record.Remove('gateway') }
        . $breakRecord { param($record) $record.Remove('source') }
        . $breakRecord { param($record) $record['ifindex'] = 0 }
        . $breakRecord { param($record) $record.Remove('ifindex') }
        . $breakRecord { param($record) $record['gateway'] = '8.8.8.8' }
        . $breakRecord { param($record) $record['gateway'] = '127.0.0.1' }
        . $breakRecord { param($record) $record['source'] = '169.254.10.9' }
        . $breakRecord { param($record) $record['source'] = '224.0.0.1' }
        . $breakRecord { param($record) $record['source'] = $record['gateway'] }
        . $breakRecord { param($record) $record['prefix_length'] = 40 }
        . $breakRecord { param($record) $record['prefix_length'] = 0 }
        # Stale record: backdate the write time beyond the freshness limit.
        . $writeRecord $validRecord
        [IO.File]::SetLastWriteTimeUtc($tempActive, [DateTime]::UtcNow.AddSeconds(-7200))
        try {
            Read-SoftApActiveFile -Path $tempActive -MaxAge 600
            throw 'stale active record was accepted'
        } catch {
            if ($_.Exception.Message -notmatch 'stale') { throw }
        }
        # Malformed JSON and missing-file fail closed.
        Set-Content -LiteralPath $tempActive -Value '{not-json'
        try {
            Read-SoftApActiveFile -Path $tempActive -MaxAge 600
            throw 'malformed active record was accepted'
        } catch {
            if ($_.Exception.Message -notmatch 'not valid JSON') { throw }
        }
        Remove-Item -LiteralPath $tempActive -Force
        try {
            Read-SoftApActiveFile -Path $tempActive -MaxAge 600
            throw 'missing active record was accepted'
        } catch {
            if ($_.Exception.Message -notmatch 'missing') { throw }
        }
    } finally {
        Remove-Item -LiteralPath $tempActive -ErrorAction SilentlyContinue
    }

    Write-Host 'SOFTAP DISCOVERY SELFTEST PASS'
    exit 0
}

switch ($Command) {
    'resolve' { Invoke-Resolve }
    'active' { Invoke-Active }
    'selftest' { Invoke-SelfTest }
}
