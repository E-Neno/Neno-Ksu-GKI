[CmdletBinding()]
param(
    [ValidateSet('snapshot', 'apply', 'adopt', 'remove', 'status', 'selftest')]
    [string]$Command = 'status',
    [string]$SessionId,
    [string]$StoreRoot = (Join-Path $env:LOCALAPPDATA 'Neno\MemBridge'),
    [string]$HostAddress = '192.168.42.2',
    [ValidateRange(1, 30)]
    [int]$PrefixLength = 30,
    [ValidateRange(1, 120)]
    [int]$WaitSeconds = 45
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$NcmRoot = Join-Path $StoreRoot 'ncm'
$SessionsRoot = Join-Path $NcmRoot 'sessions'
$ActivePath = Join-Path $NcmRoot 'active.json'

function Assert-SafeSessionId {
    param([Parameter(Mandatory)][string]$Value)

    if ($Value -notmatch '^[A-Za-z0-9._-]{1,128}$') {
        throw 'NCM session ID contains unsupported characters'
    }
}

function Assert-Directory {
    param([Parameter(Mandatory)][string]$Path)

    New-Item -ItemType Directory -Force -Path $Path | Out-Null
    $item = Get-Item -LiteralPath $Path
    if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "NCM state directory must not be a reparse point: $Path"
    }
}

function Write-AtomicJson {
    param([Parameter(Mandatory)][string]$Path, [Parameter(Mandatory)]$Value)

    $directory = Split-Path -Parent $Path
    Assert-Directory -Path $directory
    $temporary = Join-Path $directory ('.new-' + [Guid]::NewGuid().ToString('N'))
    try {
        $json = ($Value | ConvertTo-Json -Depth 8 -Compress) + "`n"
        [IO.File]::WriteAllText($temporary, $json, [Text.UTF8Encoding]::new($false))
        Move-Item -LiteralPath $temporary -Destination $Path -Force
    } finally {
        if (Test-Path -LiteralPath $temporary -PathType Leaf) {
            Remove-Item -LiteralPath $temporary -Force
        }
    }
}

function Read-JsonFile {
    param([Parameter(Mandatory)][string]$Path)

    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "Required NCM state file is missing: $Path"
    }
    return [IO.File]::ReadAllText($Path, [Text.UTF8Encoding]::new($false)) |
        ConvertFrom-Json
}

function Test-IsAdministrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Assert-Administrator {
    if (-not (Test-IsAdministrator)) {
        throw 'This NCM host operation requires an elevated PowerShell process'
    }
}

function Get-NcmAdapterSnapshot {
    return @(
        Get-NetAdapter -IncludeHidden | ForEach-Object {
            [pscustomobject]@{
                interface_guid = ([string]$_.InterfaceGuid).Trim('{}').ToLowerInvariant()
                interface_index = [int]$_.ifIndex
                name = [string]$_.Name
                description = [string]$_.InterfaceDescription
                status = [string]$_.Status
                media_state = [string]$_.MediaConnectionState
                pnp_device_id = [string]$_.PnPDeviceID
                hardware = [bool]$_.HardwareInterface
                virtual = [bool]$_.Virtual
                connector_present = [bool]$_.ConnectorPresent
            }
        }
    )
}

function Get-NcmAddressSnapshot {
    param([Parameter(Mandatory)][string]$Address)

    return @(
        Get-NetIPAddress -IPAddress $Address -AddressFamily IPv4 -PolicyStore ActiveStore `
            -ErrorAction SilentlyContinue | ForEach-Object {
                [pscustomobject]@{
                    ip_address = [string]$_.IPAddress
                    prefix_length = [int]$_.PrefixLength
                    interface_index = [int]$_.InterfaceIndex
                    address_state = [string]$_.AddressState
                }
            }
    )
}

function New-NcmHealthResult {
    param(
        [Parameter(Mandatory)][ValidateSet('absent', 'invalid', 'retained')][string]$RecordState,
        [Parameter(Mandatory)][ValidateSet('absent', 'ready', 'stale')][string]$HostL3,
        [Parameter(Mandatory)][string]$Reason,
        [AllowNull()]$State,
        [AllowNull()]$Adapter
    )

    return [pscustomobject]@{
        record_state = $RecordState
        host_l3 = $HostL3
        reason = $Reason
        recorded_interface_index = if ($null -eq $State) { $null } else { [int]$State.interface_index }
        interface_index = if ($null -eq $Adapter) { $null } else { [int]$Adapter.interface_index }
        interface_guid = if ($null -eq $Adapter) { $null } else { [string]$Adapter.interface_guid }
        pnp_device_id = if ($null -eq $Adapter) { $null } else { [string]$Adapter.pnp_device_id }
    }
}

function Get-RecordedNcmHealth {
    param(
        [AllowNull()]$State,
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$Adapters,
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$Addresses
    )

    if ($null -eq $State) {
        return New-NcmHealthResult -RecordState absent -HostL3 absent -Reason 'no-record' `
            -State $null -Adapter $null
    }
    try {
        Assert-ActiveState -State $State
    } catch {
        return New-NcmHealthResult -RecordState invalid -HostL3 stale -Reason 'record-invalid' `
            -State $State -Adapter $null
    }
    $matchingAdapters = @($Adapters | Where-Object {
        ([string]$_.interface_guid).Trim('{}').ToLowerInvariant() -eq [string]$State.interface_guid
    })
    if ($matchingAdapters.Count -eq 0) {
        return New-NcmHealthResult -RecordState retained -HostL3 stale -Reason 'adapter-missing' `
            -State $State -Adapter $null
    }
    if ($matchingAdapters.Count -ne 1) {
        return New-NcmHealthResult -RecordState retained -HostL3 stale -Reason 'adapter-ambiguous' `
            -State $State -Adapter $null
    }
    $adapter = $matchingAdapters[0]
    if ([string]$adapter.pnp_device_id -ine [string]$State.pnp_device_id) {
        return New-NcmHealthResult -RecordState retained -HostL3 stale -Reason 'identity-mismatch' `
            -State $State -Adapter $adapter
    }
    if ([string]$adapter.status -ne 'Up' -or [string]$adapter.media_state -ne 'Connected') {
        return New-NcmHealthResult -RecordState retained -HostL3 stale -Reason 'link-down' `
            -State $State -Adapter $adapter
    }
    $expectedAddresses = @($Addresses | Where-Object {
        [string]$_.ip_address -eq [string]$State.address -and
        [int]$_.prefix_length -eq [int]$State.prefix_length
    })
    $adapterAddresses = @($expectedAddresses | Where-Object {
        [int]$_.interface_index -eq [int]$adapter.interface_index
    })
    if ($adapterAddresses.Count -eq 0) {
        $reason = if ($expectedAddresses.Count -eq 0) { 'address-missing' } else { 'address-on-other-adapter' }
        return New-NcmHealthResult -RecordState retained -HostL3 stale -Reason $reason `
            -State $State -Adapter $adapter
    }
    if ($adapterAddresses.Count -ne 1) {
        return New-NcmHealthResult -RecordState retained -HostL3 stale -Reason 'address-ambiguous' `
            -State $State -Adapter $adapter
    }
    if ([string]$adapterAddresses[0].address_state -ne 'Preferred') {
        return New-NcmHealthResult -RecordState retained -HostL3 stale -Reason 'address-not-preferred' `
            -State $State -Adapter $adapter
    }
    return New-NcmHealthResult -RecordState retained -HostL3 ready -Reason ready `
        -State $State -Adapter $adapter
}

function Select-NcmAdapterCandidate {
    param(
        [Parameter(Mandatory)][object[]]$Current,
        [Parameter(Mandatory)][object[]]$Baseline
    )

    $before = @{}
    foreach ($adapter in $Baseline) {
        $before[[string]$adapter.interface_guid] = $adapter
    }
    $candidates = @(
        foreach ($adapter in $Current) {
            if ([string]$adapter.status -ne 'Up' -or
                [string]$adapter.media_state -ne 'Connected' -or
                -not [bool]$adapter.hardware -or [bool]$adapter.virtual -or
                -not [bool]$adapter.connector_present -or
                [string]$adapter.pnp_device_id -notmatch '^USB\\') {
                continue
            }
            $guid = [string]$adapter.interface_guid
            $old = $before[$guid]
            if ($null -eq $old -or [string]$old.status -ne 'Up' -or
                [string]$old.media_state -ne 'Connected') {
                $adapter
            }
        }
    )
    if ($candidates.Count -ne 1) {
        $summary = @($candidates | ForEach-Object {
            "$($_.interface_index):$($_.name):$($_.description)"
        })
        throw "Expected exactly one newly usable USB network adapter; found $($candidates.Count): $([string]::Join(', ', $summary))"
    }
    return $candidates[0]
}

function Wait-NcmAdapterCandidate {
    param([Parameter(Mandatory)][object[]]$Baseline)

    $timer = [Diagnostics.Stopwatch]::StartNew()
    $lastError = $null
    while ($timer.Elapsed.TotalSeconds -lt $WaitSeconds) {
        try {
            return Select-NcmAdapterCandidate -Current (Get-NcmAdapterSnapshot) -Baseline $Baseline
        } catch {
            $lastError = $_
        }
        Start-Sleep -Milliseconds 250
    }
    if ($null -ne $lastError) {
        throw "NCM adapter did not become uniquely usable within $WaitSeconds seconds: $($lastError.Exception.Message)"
    }
    throw "NCM adapter did not become usable within $WaitSeconds seconds"
}

function Test-UsbNcmAdapterIdentity {
    param([Parameter(Mandatory)]$Adapter)

    return [string]$Adapter.description -match '^UsbNcm Host Device(?: #\d+)?$' -and
        [string]$Adapter.pnp_device_id -match '^USB\\VID_05C6&PID_908C&MI_00\\'
}

function Test-NcmAdapterAdoptable {
    param([Parameter(Mandatory)]$Adapter)

    return (Test-UsbNcmAdapterIdentity -Adapter $Adapter) -and
        [string]$Adapter.status -eq 'Up' -and
        [string]$Adapter.media_state -eq 'Connected' -and
        [bool]$Adapter.hardware -and -not [bool]$Adapter.virtual -and [bool]$Adapter.connector_present
}

function Select-NcmAdapterForAdoption {
    param([Parameter(Mandatory)][object[]]$Adapters)

    $candidates = @($Adapters | Where-Object {
        Test-NcmAdapterAdoptable -Adapter $_
    })
    if ($candidates.Count -ne 1) {
        $summary = @($candidates | ForEach-Object {
            "$($_.interface_index):$($_.name):$($_.pnp_device_id)"
        })
        throw "Expected exactly one connected UsbNcm adapter for adoption; found $($candidates.Count): $([string]::Join(', ', $summary))"
    }
    return $candidates[0]
}

function Find-NcmAdapterForAdoption {
    return Select-NcmAdapterForAdoption -Adapters @(Get-NcmAdapterSnapshot)
}

function Assert-AdapterSafeForNcm {
    param([Parameter(Mandatory)]$Adapter)

    if ([string]$Adapter.pnp_device_id -notmatch '^USB\\') {
        throw 'Selected NCM adapter is not backed by the USB bus'
    }
    $defaultRoutes = @(Get-NetRoute -InterfaceIndex $Adapter.interface_index `
        -DestinationPrefix '0.0.0.0/0' -ErrorAction SilentlyContinue)
    if ($defaultRoutes.Count -ne 0) {
        throw 'Selected NCM adapter already owns a default IPv4 route'
    }
    $addresses = @(Get-NetIPAddress -InterfaceIndex $Adapter.interface_index `
        -AddressFamily IPv4 -ErrorAction SilentlyContinue)
    $unexpected = @($addresses | Where-Object {
        $_.IPAddress -and $_.IPAddress -notlike '169.254.*'
    })
    if ($unexpected.Count -ne 0) {
        throw "Selected NCM adapter already has a non-link-local IPv4 address: $($unexpected.IPAddress -join ',')"
    }
    $collision = @(Get-NetIPAddress -IPAddress $HostAddress -AddressFamily IPv4 `
        -ErrorAction SilentlyContinue)
    if ($collision.Count -ne 0) {
        throw "NCM Host address already exists on a Windows interface: $HostAddress"
    }
}

function Get-NcmExternalAdoptionState {
    param(
        [Parameter(Mandatory)]$Adapter,
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$AdapterAddresses,
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$HostAddresses,
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$DefaultRoutes,
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$IpInterfaces
    )

    $matchingHostAddresses = @($HostAddresses | Where-Object {
        [string]$_.IPAddress -eq $HostAddress
    })
    if ($matchingHostAddresses.Count -eq 0) {
        return $null
    }
    if (-not (Test-NcmAdapterAdoptable -Adapter $Adapter)) {
        throw 'External NCM adoption adapter failed identity validation'
    }
    if ($DefaultRoutes.Count -ne 0) {
        throw 'External NCM adoption adapter owns a default IPv4 route'
    }
    if ($IpInterfaces.Count -ne 1 -or [string]$IpInterfaces[0].Dhcp -ne 'Disabled') {
        throw 'External NCM adoption requires one IPv4 interface with DHCP disabled'
    }
    if ($matchingHostAddresses.Count -ne 1) {
        throw "External NCM adoption requires exactly one Host address: $HostAddress"
    }
    $existingHostAddress = $matchingHostAddresses[0]
    if ([int]$existingHostAddress.InterfaceIndex -ne [int]$Adapter.interface_index) {
        throw 'External NCM Host address is on a different interface'
    }
    if ([int]$existingHostAddress.PrefixLength -ne $PrefixLength -or
        [string]$existingHostAddress.AddressState -ne 'Preferred' -or
        [string]$existingHostAddress.PrefixOrigin -ne 'Manual') {
        throw 'External NCM Host address is not the expected Preferred manual /30'
    }
    $nonLinkLocal = @($AdapterAddresses | Where-Object {
        [string]$_.IPAddress -and [string]$_.IPAddress -notlike '169.254.*'
    })
    if ($nonLinkLocal.Count -ne 1 -or
        [string]$nonLinkLocal[0].IPAddress -ne $HostAddress -or
        [int]$nonLinkLocal[0].PrefixLength -ne $PrefixLength -or
        [string]$nonLinkLocal[0].AddressState -ne 'Preferred' -or
        [string]$nonLinkLocal[0].PrefixOrigin -ne 'Manual') {
        throw 'External NCM adoption adapter has unexpected non-link-local IPv4 state'
    }
    return [pscustomobject]@{
        dhcp_observed = 'Disabled'
    }
}

function Get-NcmExternalAdapterState {
    param([Parameter(Mandatory)]$Adapter)

    $ipv4Addresses = @(Get-NetIPAddress -AddressFamily IPv4 -PolicyStore ActiveStore -ErrorAction Stop)
    $adapterRoutes = @(Get-NetRoute -InterfaceIndex $Adapter.interface_index -AddressFamily IPv4 -ErrorAction Stop)
    return Get-NcmExternalAdoptionState `
        -Adapter $Adapter `
        -AdapterAddresses @($ipv4Addresses | Where-Object {
            [int]$_.InterfaceIndex -eq [int]$Adapter.interface_index
        }) `
        -HostAddresses @($ipv4Addresses | Where-Object {
            [string]$_.IPAddress -eq $HostAddress
        }) `
        -DefaultRoutes @($adapterRoutes | Where-Object {
            [string]$_.DestinationPrefix -eq '0.0.0.0/0'
        }) `
        -IpInterfaces @(Get-NetIPInterface -InterfaceIndex $Adapter.interface_index `
            -AddressFamily IPv4 -ErrorAction Stop)
}

function Test-NcmExternalAdoptionPending {
    param(
        [Parameter(Mandatory)]$Adapter,
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$AdapterAddresses,
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$HostAddresses,
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$DefaultRoutes,
        [Parameter(Mandatory)][AllowEmptyCollection()][object[]]$IpInterfaces
    )

    $matchingHostAddresses = @($HostAddresses | Where-Object {
        [string]$_.IPAddress -eq $HostAddress
    })
    if ($matchingHostAddresses.Count -lt 1 -or
        @($matchingHostAddresses | Where-Object {
            [int]$_.InterfaceIndex -ne [int]$Adapter.interface_index -or
            [int]$_.PrefixLength -ne $PrefixLength -or
            [string]$_.PrefixOrigin -ne 'Manual'
        }).Count -ne 0 -or
        $DefaultRoutes.Count -ne 0 -or
        $IpInterfaces.Count -ne 1 -or [string]$IpInterfaces[0].Dhcp -ne 'Disabled') {
        return $false
    }
    $nonLinkLocal = @($AdapterAddresses | Where-Object {
        [string]$_.IPAddress -and [string]$_.IPAddress -notlike '169.254.*'
    })
    if ($nonLinkLocal.Count -lt 1 -or
        @($nonLinkLocal | Where-Object {
            [string]$_.IPAddress -ne $HostAddress -or
            [int]$_.InterfaceIndex -ne [int]$Adapter.interface_index -or
            [int]$_.PrefixLength -ne $PrefixLength -or
            [string]$_.PrefixOrigin -ne 'Manual'
        }).Count -ne 0) {
        return $false
    }
    return $matchingHostAddresses.Count -ne 1 -or $nonLinkLocal.Count -ne 1 -or
        @($matchingHostAddresses | Where-Object {
            [string]$_.AddressState -ne 'Preferred'
        }).Count -ne 0 -or
        @($nonLinkLocal | Where-Object {
            [string]$_.AddressState -ne 'Preferred'
        }).Count -ne 0
}

function Wait-NcmExternalAdapterState {
    param([Parameter(Mandatory)]$Adapter)

    $timer = [Diagnostics.Stopwatch]::StartNew()
    while ($true) {
        try {
            return Get-NcmExternalAdapterState -Adapter $Adapter
        } catch {
            $ipv4Addresses = @(Get-NetIPAddress -AddressFamily IPv4 -PolicyStore ActiveStore -ErrorAction Stop)
            $adapterRoutes = @(Get-NetRoute -InterfaceIndex $Adapter.interface_index -AddressFamily IPv4 -ErrorAction Stop)
            $pending = Test-NcmExternalAdoptionPending `
                -Adapter $Adapter `
                -AdapterAddresses @($ipv4Addresses | Where-Object {
                    [int]$_.InterfaceIndex -eq [int]$Adapter.interface_index
                }) `
                -HostAddresses @($ipv4Addresses | Where-Object {
                    [string]$_.IPAddress -eq $HostAddress
                }) `
                -DefaultRoutes @($adapterRoutes | Where-Object {
                    [string]$_.DestinationPrefix -eq '0.0.0.0/0'
                }) `
                -IpInterfaces @(Get-NetIPInterface -InterfaceIndex $Adapter.interface_index `
                    -AddressFamily IPv4 -ErrorAction Stop)
            if (-not $pending) {
                throw
            }
            if ($timer.Elapsed.TotalSeconds -ge $WaitSeconds) {
                throw "External NCM Host address did not become Preferred within $WaitSeconds seconds"
            }
            Start-Sleep -Milliseconds 250
        }
    }
}

function Write-NcmExternalActiveState {
    param(
        [Parameter(Mandatory)]$Adapter,
        [Parameter(Mandatory)]$External
    )

    $state = [pscustomobject]@{
        schema = 1
        session_id = $SessionId
        configured_utc = [DateTime]::UtcNow.ToString('o')
        interface_guid = [string]$Adapter.interface_guid
        interface_index = [int]$Adapter.interface_index
        name = [string]$Adapter.name
        description = [string]$Adapter.description
        pnp_device_id = [string]$Adapter.pnp_device_id
        address = $HostAddress
        prefix_length = $PrefixLength
        network_ownership = 'external'
        dhcp_observed = [string]$External.dhcp_observed
        adopted = $true
    }
    Write-AtomicJson -Path $ActivePath -Value $state
    return $state
}

function Invoke-NcmConfigurationTransaction {
    param(
        [Parameter(Mandatory)][scriptblock]$DisableDhcp,
        [Parameter(Mandatory)][scriptblock]$AddAddress,
        [Parameter(Mandatory)][scriptblock]$VerifyAddress,
        [Parameter(Mandatory)][scriptblock]$CommitState,
        [Parameter(Mandatory)][scriptblock]$RemoveAddress,
        [Parameter(Mandatory)][scriptblock]$RestoreDhcp
    )

    $dhcpTouched = $false
    $addressTouched = $false
    try {
        $dhcpTouched = $true
        & $DisableDhcp
        $addressTouched = $true
        & $AddAddress
        & $VerifyAddress
        & $CommitState
    } catch {
        $primary = $_
        $rollbackErrors = [Collections.Generic.List[string]]::new()
        if ($addressTouched) {
            try { & $RemoveAddress } catch { $rollbackErrors.Add("address: $($_.Exception.Message)") }
        }
        if ($dhcpTouched) {
            try { & $RestoreDhcp } catch { $rollbackErrors.Add("DHCP: $($_.Exception.Message)") }
        }
        if ($rollbackErrors.Count -ne 0) {
            throw "$($primary.Exception.Message); Host rollback failed: $([string]::Join('; ', $rollbackErrors))"
        }
        throw $primary
    }
}

function Invoke-NcmCleanupTransaction {
    param(
        [Parameter(Mandatory)][scriptblock]$RemoveAddress,
        [Parameter(Mandatory)][scriptblock]$RestoreDhcp,
        [Parameter(Mandatory)][scriptblock]$VerifyRemoved,
        [Parameter(Mandatory)][scriptblock]$CommitCleanup
    )

    & $RemoveAddress
    & $RestoreDhcp
    & $VerifyRemoved
    & $CommitCleanup
}

function Invoke-Snapshot {
    Assert-SafeSessionId -Value $SessionId
    $sessionRoot = Join-Path $SessionsRoot $SessionId
    $baselinePath = Join-Path $sessionRoot 'baseline.json'
    $snapshot = [pscustomobject]@{
        schema = 1
        created_utc = [DateTime]::UtcNow.ToString('o')
        adapters = @(Get-NcmAdapterSnapshot)
    }
    Write-AtomicJson -Path $baselinePath -Value $snapshot
    return [pscustomobject]@{ baseline = $baselinePath; adapter_count = $snapshot.adapters.Count }
}

function Invoke-Apply {
    param([AllowNull()]$AdoptAdapter)

    Assert-Administrator
    Assert-SafeSessionId -Value $SessionId
    if (Test-Path -LiteralPath $ActivePath -PathType Leaf) {
        throw "An NCM Host configuration is already active: $ActivePath"
    }
    if ($null -eq $AdoptAdapter) {
        $baselinePath = Join-Path (Join-Path $SessionsRoot $SessionId) 'baseline.json'
        $baselineDocument = Read-JsonFile -Path $baselinePath
        if ([int]$baselineDocument.schema -ne 1) {
            throw 'Unsupported NCM baseline schema'
        }
        $adapter = Wait-NcmAdapterCandidate -Baseline @($baselineDocument.adapters)
    } else {
        $adapter = $AdoptAdapter
    }
    $external = Wait-NcmExternalAdapterState -Adapter $adapter
    if ($null -ne $external) {
        return Write-NcmExternalActiveState -Adapter $adapter -External $external
    }
    Assert-AdapterSafeForNcm -Adapter $adapter
    $ipInterface = @(Get-NetIPInterface -InterfaceIndex $adapter.interface_index `
        -AddressFamily IPv4 -ErrorAction Stop)
    if ($ipInterface.Count -ne 1) {
        throw 'Selected NCM adapter does not have exactly one IPv4 interface'
    }
    $dhcpBefore = [string]$ipInterface[0].Dhcp
    if ($dhcpBefore -notin @('Enabled', 'Disabled')) {
        throw "Unsupported DHCP state on NCM adapter: $dhcpBefore"
    }
    $state = [pscustomobject]@{
        schema = 1
        session_id = $SessionId
        configured_utc = [DateTime]::UtcNow.ToString('o')
        interface_guid = [string]$adapter.interface_guid
        interface_index = [int]$adapter.interface_index
        name = [string]$adapter.name
        description = [string]$adapter.description
        pnp_device_id = [string]$adapter.pnp_device_id
        address = $HostAddress
        prefix_length = $PrefixLength
        network_ownership = 'lifecycle'
        dhcp_before = $dhcpBefore
        adopted = $null -ne $AdoptAdapter
    }
    $removeAddress = {
        $existing = @(Get-NetIPAddress -InterfaceIndex $adapter.interface_index `
            -IPAddress $HostAddress -AddressFamily IPv4 -PolicyStore ActiveStore `
            -ErrorAction SilentlyContinue)
        if ($existing.Count -ne 0) {
            Remove-NetIPAddress -InterfaceIndex $adapter.interface_index `
                -IPAddress $HostAddress -AddressFamily IPv4 -PolicyStore ActiveStore `
                -Confirm:$false
        }
    }
    $restoreDhcp = {
        Set-NetIPInterface -InterfaceIndex $adapter.interface_index -AddressFamily IPv4 `
            -Dhcp $dhcpBefore -PolicyStore ActiveStore
    }
    Invoke-NcmConfigurationTransaction `
        -DisableDhcp {
            Set-NetIPInterface -InterfaceIndex $adapter.interface_index -AddressFamily IPv4 `
                -Dhcp Disabled -PolicyStore ActiveStore
        } `
        -AddAddress {
            New-NetIPAddress -InterfaceIndex $adapter.interface_index -IPAddress $HostAddress `
                -PrefixLength $PrefixLength -AddressFamily IPv4 -PolicyStore ActiveStore `
                -Confirm:$false | Out-Null
        } `
        -VerifyAddress {
            $timer = [Diagnostics.Stopwatch]::StartNew()
            $lastStates = @()
            $preferred = $false
            while ($timer.Elapsed.TotalSeconds -lt $WaitSeconds -and -not $preferred) {
                $installed = @(Get-NetIPAddress -InterfaceIndex $adapter.interface_index `
                    -IPAddress $HostAddress -AddressFamily IPv4 -PolicyStore ActiveStore `
                    -ErrorAction Stop | Where-Object { [int]$_.PrefixLength -eq $PrefixLength })
                if ($installed.Count -eq 1 -and [string]$installed[0].AddressState -eq 'Preferred') {
                    $preferred = $true
                    continue
                }
                $lastStates = @($installed | ForEach-Object { [string]$_.AddressState })
                Start-Sleep -Milliseconds 250
            }
            if (-not $preferred) {
                $detail = if ($lastStates.Count -eq 0) { 'missing' } else { [string]::Join(',', $lastStates) }
                throw "Temporary NCM Host address did not become Preferred within $WaitSeconds seconds: $detail"
            }
        } `
        -CommitState { Write-AtomicJson -Path $ActivePath -Value $state } `
        -RemoveAddress $removeAddress `
        -RestoreDhcp $restoreDhcp | Out-Null
    return $state
}

function Invoke-Adopt {
    Assert-Administrator
    Assert-SafeSessionId -Value $SessionId
    if (Test-Path -LiteralPath $ActivePath -PathType Leaf) {
        throw "An NCM Host configuration is already active: $ActivePath"
    }
    $adapter = Find-NcmAdapterForAdoption
    $external = Wait-NcmExternalAdapterState -Adapter $adapter
    if ($null -ne $external) {
        return Write-NcmExternalActiveState -Adapter $adapter -External $external
    }
    return Invoke-Apply -AdoptAdapter $adapter
}

function Get-NcmNetworkOwnership {
    param([Parameter(Mandatory)]$State)

    $property = $State.PSObject.Properties['network_ownership']
    if ($null -eq $property -or [string]::IsNullOrWhiteSpace([string]$property.Value)) {
        return 'lifecycle'
    }
    return [string]$property.Value
}

function Get-NcmCleanupAction {
    param([Parameter(Mandatory)]$State)

    switch (Get-NcmNetworkOwnership -State $State) {
        'lifecycle' { return 'network' }
        'external' { return 'record-only' }
        default { throw 'Unsupported NCM network ownership' }
    }
}

function Assert-ActiveState {
    param([Parameter(Mandatory)]$State)

    if ([int]$State.schema -ne 1 -or
        [string]$State.address -ne $HostAddress -or
        [int]$State.prefix_length -ne $PrefixLength -or
        [string]$State.interface_guid -notmatch '^[0-9a-f-]{36}$' -or
        [int]$State.interface_index -lt 1 -or
        [string]$State.pnp_device_id -notmatch '^USB\\') {
        throw 'NCM rollback record failed validation'
    }
    $ownership = Get-NcmNetworkOwnership -State $State
    if ($ownership -eq 'lifecycle') {
        if ([string]$State.dhcp_before -notin @('Enabled', 'Disabled')) {
            throw 'NCM lifecycle rollback record is missing the prior DHCP state'
        }
        return
    }
    $dhcpObserved = $State.PSObject.Properties['dhcp_observed']
    if ($ownership -ne 'external' -or $null -eq $dhcpObserved -or
        [string]$dhcpObserved.Value -ne 'Disabled') {
        throw 'NCM external adoption record failed validation'
    }
}

function Invoke-Remove {
    Assert-Administrator
    if (-not (Test-Path -LiteralPath $ActivePath -PathType Leaf)) {
        return [pscustomobject]@{ removed = $false; reason = 'not-active' }
    }
    $state = Read-JsonFile -Path $ActivePath
    Assert-ActiveState -State $state
    $adapter = @(Get-NetAdapter -IncludeHidden | Where-Object {
        ([string]$_.InterfaceGuid).Trim('{}').ToLowerInvariant() -eq [string]$state.interface_guid
    })
    if ($adapter.Count -eq 0) {
        $residualAddresses = @(Get-NetIPAddress -IPAddress $HostAddress -AddressFamily IPv4 `
            -PolicyStore ActiveStore -ErrorAction SilentlyContinue)
        $residualRoutes = @(Get-NetRoute -AddressFamily IPv4 -DestinationPrefix '192.168.42.0/30' `
            -ErrorAction SilentlyContinue)
        if ($residualAddresses.Count -ne 0 -or $residualRoutes.Count -ne 0) {
            throw 'Recorded NCM adapter is unavailable while NCM address or route state remains'
        }
        Remove-Item -LiteralPath $ActivePath -Force
        return [pscustomobject]@{
            removed = $true
            reason = 'adapter-unavailable-without-residual-state'
        }
    }
    if ($adapter.Count -ne 1 -or [string]$adapter[0].PnPDeviceID -ne [string]$state.pnp_device_id) {
        throw 'Refusing NCM cleanup because the recorded USB adapter identity changed'
    }
    if ((Get-NcmCleanupAction -State $state) -eq 'record-only') {
        Remove-Item -LiteralPath $ActivePath -Force
        return [pscustomobject]@{
            removed = $true
            reason = 'external-network-state-retained'
            interface_index = [int]$adapter[0].ifIndex
            name = [string]$adapter[0].Name
        }
    }
    Invoke-NcmCleanupTransaction `
        -RemoveAddress {
            $existing = @(Get-NetIPAddress -InterfaceIndex $adapter[0].ifIndex `
                -IPAddress $HostAddress -AddressFamily IPv4 -PolicyStore ActiveStore `
                -ErrorAction SilentlyContinue)
            if ($existing.Count -ne 0) {
                Remove-NetIPAddress -InterfaceIndex $adapter[0].ifIndex `
                    -IPAddress $HostAddress -AddressFamily IPv4 `
                    -PolicyStore ActiveStore -Confirm:$false
            }
        } `
        -RestoreDhcp {
            Set-NetIPInterface -InterfaceIndex $adapter[0].ifIndex -AddressFamily IPv4 `
                -Dhcp ([string]$state.dhcp_before) -PolicyStore ActiveStore
        } `
        -VerifyRemoved {
            $remaining = @(Get-NetIPAddress -InterfaceIndex $adapter[0].ifIndex `
                -IPAddress $HostAddress -AddressFamily IPv4 -PolicyStore ActiveStore `
                -ErrorAction SilentlyContinue)
            if ($remaining.Count -ne 0) {
                throw 'Temporary NCM Host address remains after cleanup'
            }
        } `
        -CommitCleanup { Remove-Item -LiteralPath $ActivePath -Force } | Out-Null
    return [pscustomobject]@{
        removed = $true
        interface_index = [int]$adapter[0].ifIndex
        name = [string]$adapter[0].Name
    }
}

function Invoke-Status {
    if (-not (Test-Path -LiteralPath $ActivePath -PathType Leaf)) {
        return Get-RecordedNcmHealth -State $null -Adapters @() -Addresses @()
    }
    try {
        $state = Read-JsonFile -Path $ActivePath
    } catch {
        return New-NcmHealthResult -RecordState invalid -HostL3 stale -Reason 'record-unreadable' `
            -State $null -Adapter $null
    }
    try {
        return Get-RecordedNcmHealth -State $state -Adapters @(Get-NcmAdapterSnapshot) `
            -Addresses @(Get-NcmAddressSnapshot -Address $HostAddress)
    } catch {
        return New-NcmHealthResult -RecordState retained -HostL3 stale -Reason 'live-inspection-failed' `
            -State $state -Adapter $null
    }
}

function Invoke-SelfTest {
    $base = @(
        [pscustomobject]@{ interface_guid = '00000000-0000-0000-0000-000000000001'; status = 'Disconnected'; media_state = 'Disconnected' }
    )
    $candidate = [pscustomobject]@{
        interface_guid = '00000000-0000-0000-0000-000000000001'
        interface_index = 41
        name = 'USB link'
        description = 'USB NCM'
        status = 'Up'
        media_state = 'Connected'
        pnp_device_id = 'USB\VID_0000&PID_0000\SELFTEST'
        hardware = $true
        virtual = $false
        connector_present = $true
    }
    $selected = Select-NcmAdapterCandidate -Current @($candidate) -Baseline $base
    if ($selected.interface_index -ne 41) {
        throw 'Unique adapter selection selftest failed'
    }
    try {
        Select-NcmAdapterCandidate -Current @($candidate, $candidate.PSObject.Copy()) -Baseline $base | Out-Null
        throw 'Ambiguous adapter selection was accepted'
    } catch {
        if ($_.Exception.Message -eq 'Ambiguous adapter selection was accepted') { throw }
    }
    $alreadyUp = @([pscustomobject]@{
        interface_guid = $candidate.interface_guid; status = 'Up'; media_state = 'Connected'
    })
    try {
        Select-NcmAdapterCandidate -Current @($candidate) -Baseline $alreadyUp | Out-Null
        throw 'Pre-existing active adapter was accepted'
    } catch {
        if ($_.Exception.Message -eq 'Pre-existing active adapter was accepted') { throw }
    }
    $adoptable = [pscustomobject]@{
        interface_guid = $candidate.interface_guid
        interface_index = 41
        name = 'UsbNcm'
        description = 'UsbNcm Host Device'
        status = 'Up'
        media_state = 'Connected'
        pnp_device_id = 'USB\VID_05C6&PID_908C&MI_00\SELFTEST'
        hardware = $true
        virtual = $false
        connector_present = $true
    }
    if (-not (Test-NcmAdapterAdoptable -Adapter $adoptable)) {
        throw 'Adoptable NCM identity selftest failed'
    }
    $externalAdapter = $adoptable.PSObject.Copy()
    $externalAddress = [pscustomobject]@{
        IPAddress = $HostAddress
        PrefixLength = $PrefixLength
        InterfaceIndex = $externalAdapter.interface_index
        AddressState = 'Preferred'
        PrefixOrigin = 'Manual'
    }
    $externalIpInterface = [pscustomobject]@{
        InterfaceIndex = $externalAdapter.interface_index
        Dhcp = 'Disabled'
    }
    $external = Get-NcmExternalAdoptionState `
        -Adapter $externalAdapter `
        -AdapterAddresses @($externalAddress) `
        -HostAddresses @($externalAddress) `
        -DefaultRoutes @() `
        -IpInterfaces @($externalIpInterface)
    if ([string]$external.dhcp_observed -ne 'Disabled') {
        throw 'External NCM adoption selftest did not preserve observed DHCP state'
    }
    try {
        Select-NcmAdapterForAdoption -Adapters @($externalAdapter, $externalAdapter.PSObject.Copy()) | Out-Null
        throw 'Ambiguous external NCM adapter adoption was accepted'
    } catch {
        if ($_.Exception.Message -eq 'Ambiguous external NCM adapter adoption was accepted') { throw }
    }
    $wrongPrefix = [pscustomobject]@{
        IPAddress = $HostAddress
        PrefixLength = 24
        InterfaceIndex = $externalAdapter.interface_index
        AddressState = 'Preferred'
        PrefixOrigin = 'Manual'
    }
    $tentativeAddress = [pscustomobject]@{
        IPAddress = $HostAddress
        PrefixLength = $PrefixLength
        InterfaceIndex = $externalAdapter.interface_index
        AddressState = 'Tentative'
        PrefixOrigin = 'Manual'
    }
    $otherAdapterAddress = [pscustomobject]@{
        IPAddress = $HostAddress
        PrefixLength = $PrefixLength
        InterfaceIndex = 99
        AddressState = 'Preferred'
        PrefixOrigin = 'Manual'
    }
    if (-not (Test-NcmExternalAdoptionPending `
            -Adapter $externalAdapter `
            -AdapterAddresses @($tentativeAddress) `
            -HostAddresses @($tentativeAddress) `
            -DefaultRoutes @() `
            -IpInterfaces @($externalIpInterface))) {
        throw 'Tentative exact external NCM address was not identified as pending'
    }
    $duplicateTentativeAddress = $tentativeAddress.PSObject.Copy()
    if (-not (Test-NcmExternalAdoptionPending `
            -Adapter $externalAdapter `
            -AdapterAddresses @($tentativeAddress, $duplicateTentativeAddress) `
            -HostAddresses @($tentativeAddress, $duplicateTentativeAddress) `
            -DefaultRoutes @() `
            -IpInterfaces @($externalIpInterface))) {
        throw 'Duplicate tentative exact external NCM addresses were not identified as pending'
    }
    if (Test-NcmExternalAdoptionPending `
            -Adapter $externalAdapter `
            -AdapterAddresses @($wrongPrefix) `
            -HostAddresses @($wrongPrefix) `
            -DefaultRoutes @() `
            -IpInterfaces @($externalIpInterface)) {
        throw 'Wrong-prefix external NCM address was incorrectly identified as pending'
    }
    if (Test-NcmExternalAdoptionPending `
            -Adapter $externalAdapter `
            -AdapterAddresses @($tentativeAddress, $otherAdapterAddress) `
            -HostAddresses @($tentativeAddress, $otherAdapterAddress) `
            -DefaultRoutes @() `
            -IpInterfaces @($externalIpInterface)) {
        throw 'Duplicate external NCM addresses on different interfaces were incorrectly identified as pending'
    }
    $externalCases = @(
        [pscustomobject]@{
            name = 'dhcp-enabled'
            adapter_addresses = @($externalAddress)
            host_addresses = @($externalAddress)
            default_routes = @()
            ip_interfaces = @([pscustomobject]@{ InterfaceIndex = $externalAdapter.interface_index; Dhcp = 'Enabled' })
        },
        [pscustomobject]@{
            name = 'wrong-prefix'
            adapter_addresses = @($wrongPrefix)
            host_addresses = @($wrongPrefix)
            default_routes = @()
            ip_interfaces = @($externalIpInterface)
        },
        [pscustomobject]@{
            name = 'address-not-preferred'
            adapter_addresses = @($tentativeAddress)
            host_addresses = @($tentativeAddress)
            default_routes = @()
            ip_interfaces = @($externalIpInterface)
        },
        [pscustomobject]@{
            name = 'extra-non-link-local-address'
            adapter_addresses = @($externalAddress, [pscustomobject]@{
                IPAddress = '10.0.0.2'
                PrefixLength = 24
                InterfaceIndex = $externalAdapter.interface_index
                AddressState = 'Preferred'
                PrefixOrigin = 'Manual'
            })
            host_addresses = @($externalAddress)
            default_routes = @()
            ip_interfaces = @($externalIpInterface)
        },
        [pscustomobject]@{
            name = 'default-route'
            adapter_addresses = @($externalAddress)
            host_addresses = @($externalAddress)
            default_routes = @([pscustomobject]@{
                InterfaceIndex = $externalAdapter.interface_index
                DestinationPrefix = '0.0.0.0/0'
            })
            ip_interfaces = @($externalIpInterface)
        },
        [pscustomobject]@{
            name = 'address-on-other-adapter'
            adapter_addresses = @()
            host_addresses = @($otherAdapterAddress)
            default_routes = @()
            ip_interfaces = @($externalIpInterface)
        }
    )
    foreach ($case in $externalCases) {
        try {
            Get-NcmExternalAdoptionState `
                -Adapter $externalAdapter `
                -AdapterAddresses @($case.adapter_addresses) `
                -HostAddresses @($case.host_addresses) `
                -DefaultRoutes @($case.default_routes) `
                -IpInterfaces @($case.ip_interfaces) | Out-Null
            throw "External NCM adoption selftest accepted $($case.name)"
        } catch {
            if ($_.Exception.Message -eq "External NCM adoption selftest accepted $($case.name)") { throw }
        }
    }
    $unconfigured = Get-NcmExternalAdoptionState `
        -Adapter $externalAdapter `
        -AdapterAddresses @([pscustomobject]@{
            IPAddress = '169.254.10.20'
            PrefixLength = 16
            InterfaceIndex = $externalAdapter.interface_index
            AddressState = 'Preferred'
            PrefixOrigin = 'WellKnown'
        }) `
        -HostAddresses @() `
        -DefaultRoutes @() `
        -IpInterfaces @($externalIpInterface)
    if ($null -ne $unconfigured) {
        throw 'Unconfigured NCM adapter was incorrectly treated as external adoption state'
    }
    $adoptable.pnp_device_id = 'USB\VID_05C6&PID_908C&MI_01\SELFTEST'
    if (Test-NcmAdapterAdoptable -Adapter $adoptable) {
        throw 'Non-NCM USB function was accepted for adoption'
    }
    $events = [Collections.Generic.List[string]]::new()
    try {
        Invoke-NcmConfigurationTransaction `
            -DisableDhcp { $events.Add('disable') } `
            -AddAddress { $events.Add('add') } `
            -VerifyAddress { $events.Add('verify'); throw 'injected verification failure' } `
            -CommitState { $events.Add('commit') } `
            -RemoveAddress { $events.Add('remove') } `
            -RestoreDhcp { $events.Add('restore') }
        throw 'Injected failure did not propagate'
    } catch {
        if ($_.Exception.Message -eq 'Injected failure did not propagate') { throw }
    }
    if ([string]::Join(',', $events) -ne 'disable,add,verify,remove,restore') {
        throw "Failure rollback order is invalid: $([string]::Join(',', $events))"
    }
    $cleanupEvents = [Collections.Generic.List[string]]::new()
    Invoke-NcmCleanupTransaction `
        -RemoveAddress { $cleanupEvents.Add('remove') } `
        -RestoreDhcp { $cleanupEvents.Add('restore') } `
        -VerifyRemoved { $cleanupEvents.Add('verify') } `
        -CommitCleanup { $cleanupEvents.Add('commit') }
    if ([string]::Join(',', $cleanupEvents) -ne 'remove,restore,verify,commit') {
        throw "Cleanup order is invalid: $([string]::Join(',', $cleanupEvents))"
    }
    $record = [pscustomobject]@{
        schema = 1
        interface_guid = $candidate.interface_guid
        interface_index = 5
        pnp_device_id = $candidate.pnp_device_id
        address = '192.168.42.2'
        prefix_length = 30
        dhcp_before = 'Disabled'
    }
    $externalRecord = [pscustomobject]@{
        schema = 1
        interface_guid = $candidate.interface_guid
        interface_index = 5
        pnp_device_id = $candidate.pnp_device_id
        address = $HostAddress
        prefix_length = $PrefixLength
        network_ownership = 'external'
        dhcp_observed = 'Disabled'
    }
    Assert-ActiveState -State $externalRecord
    if ((Get-NcmCleanupAction -State $externalRecord) -ne 'record-only' -or
        (Get-NcmCleanupAction -State $record) -ne 'network') {
        throw 'NCM ownership cleanup selftest failed'
    }
    $liveAdapter = [pscustomobject]@{
        interface_guid = $candidate.interface_guid
        interface_index = 4
        pnp_device_id = $candidate.pnp_device_id
        status = 'Up'
        media_state = 'Connected'
    }
    $liveAddress = [pscustomobject]@{
        ip_address = '192.168.42.2'
        prefix_length = 30
        interface_index = 4
        address_state = 'Preferred'
    }
    $healthy = Get-RecordedNcmHealth -State $record -Adapters @($liveAdapter) -Addresses @($liveAddress)
    if ($healthy.record_state -ne 'retained' -or $healthy.host_l3 -ne 'ready' -or
        $healthy.interface_index -ne 4 -or $healthy.recorded_interface_index -ne 5) {
        throw 'Recorded NCM health does not tolerate current ifIndex drift'
    }
    $healthCases = @(
        [pscustomobject]@{ name = 'adapter-missing'; adapters = @(); addresses = @($liveAddress); reason = 'adapter-missing' },
        [pscustomobject]@{ name = 'address-missing'; adapters = @($liveAdapter); addresses = @(); reason = 'address-missing' },
        [pscustomobject]@{
            name = 'address-not-preferred'
            adapters = @($liveAdapter)
            addresses = @([pscustomobject]@{
                ip_address = $liveAddress.ip_address
                prefix_length = $liveAddress.prefix_length
                interface_index = $liveAddress.interface_index
                address_state = 'Tentative'
            })
            reason = 'address-not-preferred'
        },
        [pscustomobject]@{
            name = 'identity-mismatch'
            adapters = @([pscustomobject]@{
                interface_guid = $liveAdapter.interface_guid
                interface_index = 4
                pnp_device_id = 'USB\VID_0000&PID_0000\OTHER'
                status = 'Up'
                media_state = 'Connected'
            })
            addresses = @($liveAddress)
            reason = 'identity-mismatch'
        },
        [pscustomobject]@{
            name = 'link-down'
            adapters = @([pscustomobject]@{
                interface_guid = $liveAdapter.interface_guid
                interface_index = 4
                pnp_device_id = $liveAdapter.pnp_device_id
                status = 'Down'
                media_state = 'Disconnected'
            })
            addresses = @($liveAddress)
            reason = 'link-down'
        }
    )
    foreach ($case in $healthCases) {
        $actual = Get-RecordedNcmHealth -State $record -Adapters @($case.adapters) -Addresses @($case.addresses)
        if ($actual.record_state -ne 'retained' -or $actual.host_l3 -ne 'stale' -or
            $actual.reason -ne $case.reason) {
            throw "Recorded NCM health selftest failed for $($case.name)"
        }
    }
    $absent = Get-RecordedNcmHealth -State $null -Adapters @() -Addresses @()
    if ($absent.record_state -ne 'absent' -or $absent.host_l3 -ne 'absent') {
        throw 'Absent NCM record selftest failed'
    }
    Write-Host 'MEMBRIDGE NCM HOST SELFTEST PASS'
}

if ($Command -eq 'selftest') {
    Invoke-SelfTest
    return
}
if ($Command -eq 'status') {
    Invoke-Status | ConvertTo-Json -Depth 8
    return
}
if (-not $SessionId) {
    throw '-SessionId is required for snapshot, apply, and remove'
}
Assert-SafeSessionId -Value $SessionId
$resultPath = Join-Path (Join-Path $SessionsRoot $SessionId) "$Command-result.json"
try {
    $value = switch ($Command) {
        'snapshot' { Invoke-Snapshot }
        'apply' { Invoke-Apply }
        'adopt' { Invoke-Adopt }
        'remove' { Invoke-Remove }
    }
    Write-AtomicJson -Path $resultPath -Value ([pscustomobject]@{
        ok = $true
        command = $Command
        completed_utc = [DateTime]::UtcNow.ToString('o')
        value = $value
    })
    $value | ConvertTo-Json -Depth 8
} catch {
    try {
        Write-AtomicJson -Path $resultPath -Value ([pscustomobject]@{
            ok = $false
            command = $Command
            completed_utc = [DateTime]::UtcNow.ToString('o')
            error = $_.Exception.Message
        })
    } catch {
        throw "NCM host operation and result recording both failed: $($_.Exception.Message)"
    }
    throw
}
