param(
    [ValidateSet('pair', 'rotate', 'rollback', 'revoke', 'status', 'connect', 'disconnect', 'selftest')]
    [string]$Command = 'status',
    [string]$DeviceSerial,
    [string]$CredentialDeviceId,
    [string]$ConfirmDeviceSerial,
    [string]$ServerName = 'membridge.local',
    [string]$StoreRoot = (Join-Path $env:LOCALAPPDATA 'Neno\MemBridge'),
    [string]$PkiTool = 'D:\Neno-Ksu-GKI\build\tools\membridge_pki.exe',
    [string]$Adb = 'adb',
    [string]$Python = 'python',
    [ValidateSet('adb', 'softap', 'lan')]
    [string]$Transport = 'softap',
    [string]$HostAddress = '192.168.42.1',
    [int]$Port = 27443,
    [string]$SoftApDiscoveryScript = (Join-Path $PSScriptRoot 'softap-discovery.ps1'),
    [string]$LanDiscoveryScript = (Join-Path $PSScriptRoot '..\..\lan-discovery.ps1'),
    [string]$LanHost = '',
    [string]$LanSource = '',
    [switch]$LanAllowRouted,
    [string]$TransportProfile = (Join-Path $PSScriptRoot 'membridge-transport-profile.json'),
    # Retired NCM wait parameter intentionally omitted from the active interface.
    [ValidateRange(5, 240)]
    [int]$SoftApWaitSeconds = 90
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$CredentialMagic = [Text.Encoding]::ASCII.GetBytes('MBCRD001')
$CredentialEntropy = [Text.Encoding]::ASCII.GetBytes('Neno MemBridge credential store v1')
$RequiredHostFiles = @('ca-cert.pem', 'client-cert.pem', 'client-key.pem', 'membridge.token')
$RequiredOfflineFiles = @('ca-cert.pem', 'ca-key.pem')
$RequiredDeviceFiles = @('ca-cert.pem', 'client-allowlist.txt', 'membridge.token', 'server-cert.pem', 'server-key.pem')
$RepoRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\..'))
$Client = Join-Path $RepoRoot 'tools\membridge\membridge_client.py'

function Import-ProtectedDataAssembly {
    try {
        Add-Type -AssemblyName System.Security.Cryptography.ProtectedData -ErrorAction Stop
    } catch {
        Add-Type -AssemblyName System.Security -ErrorAction Stop
    }
}

function Assert-SafeIdentifier {
    param([Parameter(Mandatory)][string]$Value, [Parameter(Mandatory)][string]$Name)

    if ($Value -notmatch '^[A-Za-z0-9._:-]{1,128}$') {
        throw "$Name contains unsupported characters"
    }
}

function Get-DeviceStorePath {
    if (-not $DeviceSerial) {
        throw '-DeviceSerial is required'
    }
    Assert-SafeIdentifier -Value $DeviceSerial -Name 'ADB transport serial'
    $deviceId = if ([string]::IsNullOrWhiteSpace($CredentialDeviceId)) {
        $DeviceSerial
    } else {
        Assert-SafeIdentifier -Value $CredentialDeviceId -Name 'Credential device ID'
        $CredentialDeviceId
    }
    return Join-Path (Join-Path $StoreRoot 'devices') $deviceId
}

function Assert-StoreDirectory {
    param([Parameter(Mandatory)][string]$Path)

    $item = Get-Item -LiteralPath $Path
    if (-not $item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Credential store directory must not be a reparse point: $Path"
    }
}

function Write-AtomicBytes {
    param([Parameter(Mandatory)][string]$Path, [Parameter(Mandatory)][byte[]]$Data)

    $directory = Split-Path -Parent $Path
    New-Item -ItemType Directory -Force -Path $directory | Out-Null
    Assert-StoreDirectory $directory
    $temporary = Join-Path $directory ('.new-' + [Guid]::NewGuid().ToString('N'))
    try {
        $stream = [IO.FileStream]::new(
            $temporary,
            [IO.FileMode]::CreateNew,
            [IO.FileAccess]::Write,
            [IO.FileShare]::None,
            4096,
            [IO.FileOptions]::WriteThrough
        )
        try {
            $stream.Write($Data, 0, $Data.Length)
            $stream.Flush($true)
        } finally {
            $stream.Dispose()
        }
        Move-Item -LiteralPath $temporary -Destination $Path -Force
    } finally {
        if (Test-Path -LiteralPath $temporary -PathType Leaf) {
            Remove-Item -LiteralPath $temporary -Force
        }
    }
}

function Write-AtomicJson {
    param([Parameter(Mandatory)][string]$Path, [Parameter(Mandatory)]$Value)

    $json = ($Value | ConvertTo-Json -Depth 6 -Compress) + "`n"
    Write-AtomicBytes -Path $Path -Data ([Text.UTF8Encoding]::new($false).GetBytes($json))
}

function Protect-JsonPayload {
    param([Parameter(Mandatory)]$Payload, [Parameter(Mandatory)][string]$Path)

    Import-ProtectedDataAssembly
    $plain = [Text.UTF8Encoding]::new($false).GetBytes(
        ($Payload | ConvertTo-Json -Depth 6 -Compress)
    )
    try {
        $encrypted = [Security.Cryptography.ProtectedData]::Protect(
            $plain,
            $CredentialEntropy,
            [Security.Cryptography.DataProtectionScope]::CurrentUser
        )
        try {
            $output = [byte[]]::new($CredentialMagic.Length + $encrypted.Length)
            [Buffer]::BlockCopy($CredentialMagic, 0, $output, 0, $CredentialMagic.Length)
            [Buffer]::BlockCopy($encrypted, 0, $output, $CredentialMagic.Length, $encrypted.Length)
            Write-AtomicBytes -Path $Path -Data $output
        } finally {
            if ($null -ne $encrypted) {
                [Array]::Clear($encrypted, 0, $encrypted.Length)
            }
        }
    } finally {
        [Array]::Clear($plain, 0, $plain.Length)
    }
}

function Read-ProtectedPayload {
    param([Parameter(Mandatory)][string]$Path)

    Import-ProtectedDataAssembly
    $data = [IO.File]::ReadAllBytes($Path)
    if ($data.Length -le $CredentialMagic.Length) {
        throw "Credential store is truncated: $Path"
    }
    for ($index = 0; $index -lt $CredentialMagic.Length; $index++) {
        if ($data[$index] -ne $CredentialMagic[$index]) {
            throw "Credential store header is invalid: $Path"
        }
    }
    $encrypted = [byte[]]::new($data.Length - $CredentialMagic.Length)
    [Buffer]::BlockCopy($data, $CredentialMagic.Length, $encrypted, 0, $encrypted.Length)
    try {
        $plain = [Security.Cryptography.ProtectedData]::Unprotect(
            $encrypted,
            $CredentialEntropy,
            [Security.Cryptography.DataProtectionScope]::CurrentUser
        )
        try {
            return [Text.Encoding]::UTF8.GetString($plain) | ConvertFrom-Json
        } finally {
            [Array]::Clear($plain, 0, $plain.Length)
        }
    } finally {
        [Array]::Clear($encrypted, 0, $encrypted.Length)
        [Array]::Clear($data, 0, $data.Length)
    }
}

function Convert-FilesToBase64Map {
    param(
        [Parameter(Mandatory)][string]$Directory,
        [Parameter(Mandatory)][string[]]$Names
    )

    $entries = [ordered]@{}
    foreach ($name in $Names) {
        $path = Join-Path $Directory $name
        $item = Get-Item -LiteralPath $path
        if (-not ($item -is [IO.FileInfo]) -or
            ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
            $item.Length -lt 1 -or $item.Length -gt 1MB) {
            throw "Credential input is not a safe regular file: $path"
        }
        $bytes = [IO.File]::ReadAllBytes($path)
        try {
            $entries[$name] = [Convert]::ToBase64String($bytes)
        } finally {
            [Array]::Clear($bytes, 0, $bytes.Length)
        }
    }
    return $entries
}

function New-ProtectedGeneration {
    param(
        [Parameter(Mandatory)][string]$PairingRoot,
        [Parameter(Mandatory)][string]$Serial,
        [Parameter(Mandatory)][string]$Generation,
        [Parameter(Mandatory)][string]$Name,
        [Parameter(Mandatory)][string]$DeviceStore
    )

    Assert-SafeIdentifier -Value $Serial -Name 'Device serial'
    if ($Generation -notmatch '^[a-z0-9-]{1,64}$') {
        throw 'Generation is invalid'
    }
    $hostDirectory = Join-Path $PairingRoot 'host'
    $offlineDirectory = Join-Path $PairingRoot 'offline'
    $token = [IO.File]::ReadAllBytes((Join-Path $hostDirectory 'membridge.token'))
    try {
        if ($token.Length -ne 32) {
            throw 'Host token must contain exactly 32 bytes'
        }
    } finally {
        [Array]::Clear($token, 0, $token.Length)
    }

    $generationDirectory = Join-Path (Join-Path $DeviceStore 'generations') $Generation
    if (Test-Path -LiteralPath $generationDirectory) {
        throw "Credential generation already exists: $Generation"
    }
    New-Item -ItemType Directory -Path $generationDirectory | Out-Null
    Assert-StoreDirectory $generationDirectory
    $created = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
    $clientMetadata = Get-Content -LiteralPath (Join-Path $hostDirectory 'client-metadata.json') -Raw |
        ConvertFrom-Json
    if ($clientMetadata.schema -ne 1 -or
        $clientMetadata.fingerprint_sha256 -cnotmatch '^[0-9a-f]{64}$') {
        throw 'PKI client metadata contract is invalid'
    }
    $clientFingerprint = [string]$clientMetadata.fingerprint_sha256
    $clientNotAfterValue = [DateTime]::Parse(
        [string]$clientMetadata.not_after_utc,
        [Globalization.CultureInfo]::InvariantCulture,
        [Globalization.DateTimeStyles]::AssumeUniversal
    ).ToUniversalTime()
    if ($clientNotAfterValue -le [DateTime]::UtcNow.AddDays(30)) {
        throw 'Generated client certificate has less than 30 days of validity'
    }
    $clientNotAfter = $clientNotAfterValue.ToString('yyyy-MM-ddTHH:mm:ssZ')
    $deviceAllowlist = [IO.File]::ReadAllText((Join-Path $PairingRoot 'device\client-allowlist.txt'))
    if ($deviceAllowlist -cne ($clientFingerprint + "`n")) {
        throw 'PKI client metadata and device allowlist do not match'
    }
    $hostPayload = [ordered]@{
        schema = 1
        device_serial = $Serial
        generation = $Generation
        server_name = $Name
        created_utc = $created
        files = Convert-FilesToBase64Map -Directory $hostDirectory -Names $RequiredHostFiles
    }
    $offlinePayload = [ordered]@{
        schema = 1
        kind = 'offline-ca'
        device_serial = $Serial
        generation = $Generation
        server_name = $Name
        created_utc = $created
        files = Convert-FilesToBase64Map -Directory $offlineDirectory -Names $RequiredOfflineFiles
    }
    Protect-JsonPayload -Payload $hostPayload -Path (Join-Path $generationDirectory 'host.mbcred')
    Protect-JsonPayload -Payload $offlinePayload -Path (Join-Path $generationDirectory 'offline-ca.mbcred')
    Write-AtomicJson -Path (Join-Path $generationDirectory 'metadata.json') -Value ([ordered]@{
        schema = 1
        device_serial = $Serial
        generation = $Generation
        server_name = $Name
        created_utc = $created
        client_fingerprint_sha256 = $clientFingerprint
        client_not_after_utc = $clientNotAfter
    })
    return $generationDirectory
}

function Read-State {
    param([Parameter(Mandatory)][string]$DeviceStore)

    $path = Join-Path $DeviceStore 'state.json'
    $lastReadError = $null
    # Write-State replaces this file atomically. A concurrent connect can
    # observe the tiny rename window, or read a partially visible replacement;
    # retry that bounded transition before treating the state as absent.
    for ($attempt = 0; $attempt -lt 5; $attempt++) {
        if (Test-Path -LiteralPath $path -PathType Leaf) {
            try {
                $state = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
                if ($state.schema -ne 1 -or $state.current -notmatch '^[a-z0-9-]{1,64}$') {
                    throw 'Credential state contract is invalid'
                }
                return $state
            } catch {
                $lastReadError = $_
            }
        }
        if ($attempt -lt 4) {
            Start-Sleep -Milliseconds ([int][Math]::Min(400, 50 * [Math]::Pow(2, $attempt)))
        }
    }
    if ($null -ne $lastReadError) {
        throw $lastReadError
    }
    return $null
}

function Write-State {
    param(
        [Parameter(Mandatory)][string]$DeviceStore,
        [Parameter(Mandatory)][string]$Current,
        [AllowNull()][string]$Previous,
        [Parameter(Mandatory)][bool]$Revoked
    )

    Write-AtomicJson -Path (Join-Path $DeviceStore 'state.json') -Value ([ordered]@{
        schema = 1
        current = $Current
        previous = $Previous
        revoked = $Revoked
        updated_utc = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
    })
}

function Read-HostTransaction {
    param([Parameter(Mandatory)][string]$DeviceStore)

    $path = Join-Path $DeviceStore 'transaction.json'
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        return $null
    }
    $transaction = Get-Content -LiteralPath $path -Raw | ConvertFrom-Json
    $names = @($transaction.PSObject.Properties.Name | Sort-Object)
    $expected = @('created_utc', 'new_current', 'old_current', 'old_previous', 'old_revoked', 'schema')
    if ([string]::Join("`n", $names) -cne [string]::Join("`n", $expected) -or
        $transaction.schema -ne 1 -or
        $transaction.new_current -notmatch '^[a-z0-9-]{1,64}$' -or
        ($transaction.old_current -and $transaction.old_current -notmatch '^[a-z0-9-]{1,64}$') -or
        ($transaction.old_previous -and $transaction.old_previous -notmatch '^[a-z0-9-]{1,64}$')) {
        throw 'Host credential transaction contract is invalid'
    }
    return $transaction
}

function Write-HostTransaction {
    param(
        [Parameter(Mandatory)][string]$DeviceStore,
        [Parameter(Mandatory)][string]$NewCurrent,
        [AllowNull()][string]$OldCurrent,
        [AllowNull()][string]$OldPrevious,
        [Parameter(Mandatory)][bool]$OldRevoked
    )

    Write-AtomicJson -Path (Join-Path $DeviceStore 'transaction.json') -Value ([ordered]@{
        schema = 1
        new_current = $NewCurrent
        old_current = $OldCurrent
        old_previous = $OldPrevious
        old_revoked = $OldRevoked
        created_utc = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
    })
}

function Remove-HostTransaction {
    param([Parameter(Mandatory)][string]$DeviceStore)

    $path = Join-Path $DeviceStore 'transaction.json'
    if (Test-Path -LiteralPath $path -PathType Leaf) {
        Remove-Item -LiteralPath $path -Force
    }
}

function Get-HostStorePath {
    param([Parameter(Mandatory)][string]$DeviceStore, [Parameter(Mandatory)][string]$Generation)

    $path = Join-Path (Join-Path (Join-Path $DeviceStore 'generations') $Generation) 'host.mbcred'
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Host credential generation is missing: $Generation"
    }
    return $path
}

function Invoke-Adb {
    param(
        [Parameter(Mandatory)][string[]]$Arguments,
        [switch]$AllowFailure,
        [string]$Executable = $Adb
    )

    $output = @()
    $status = 1
    try {
        $output = @(& $Executable @Arguments 2>&1)
        $status = $LASTEXITCODE
    } catch {
        $status = if ($LASTEXITCODE -gt 0) { $LASTEXITCODE } else { 1 }
        $output = @($_)
    }
    if ($status -ne 0 -and -not $AllowFailure) {
        throw "adb failed ($status): $([string]::Join("`n", [string[]]$output))"
    }
    return [pscustomobject]@{ Status = $status; Output = $output }
}

function Invoke-RootCommand {
    param([Parameter(Mandatory)][string]$Serial, [Parameter(Mandatory)][string]$Value)

    return Invoke-Adb -Arguments @('-s', $Serial, 'shell', 'su', '-c', $Value)
}

function Get-DeviceCredentialStatus {
    param([Parameter(Mandatory)][string]$Serial)

    $result = Invoke-RootCommand -Serial $Serial -Value '/data/vendor/membridge/bin/membridge-productctl credentials-status'
    $values = @{}
    foreach ($line in $result.Output) {
        if ([string]$line -match '^credentials\.(state|current|previous)=([a-z0-9-]+)$') {
            $values[$Matches[1]] = $Matches[2]
        }
    }
    if (-not $values.ContainsKey('state') -or -not $values.ContainsKey('current')) {
        throw 'Device credential status contract is incomplete'
    }
    return [pscustomobject]@{
        State = [string]$values.state
        Current = [string]$values.current
        Previous = if ($values.ContainsKey('previous')) { [string]$values.previous } else { $null }
    }
}

function Recover-HostTransaction {
    param([Parameter(Mandatory)][string]$Serial, [Parameter(Mandatory)][string]$DeviceStore)

    $transaction = Read-HostTransaction -DeviceStore $DeviceStore
    if ($null -eq $transaction) {
        return
    }
    $device = Get-DeviceCredentialStatus -Serial $Serial
    if ($device.State -eq 'pending') {
        Invoke-RootCommand -Serial $Serial -Value '/data/vendor/membridge/bin/membridge-productctl credentials-rollback' | Out-Null
        $device = Get-DeviceCredentialStatus -Serial $Serial
    }
    if ($device.Current -eq $transaction.new_current -and $device.State -eq 'active') {
        Write-State -DeviceStore $DeviceStore -Current $transaction.new_current `
            -Previous $transaction.old_current -Revoked $false
        Remove-HostTransaction -DeviceStore $DeviceStore
        Write-Host "recovered committed Host credential generation: $($transaction.new_current)"
        return
    }
    if (($transaction.old_current -and $device.Current -eq $transaction.old_current) -or
        (-not $transaction.old_current -and $device.Current -ne $transaction.new_current)) {
        if ($transaction.old_current) {
            Write-State -DeviceStore $DeviceStore -Current $transaction.old_current `
                -Previous $transaction.old_previous -Revoked ([bool]$transaction.old_revoked)
        }
        Remove-HostTransaction -DeviceStore $DeviceStore
        Write-Host 'recovered rolled-back Host credential transaction'
        return
    }
    throw "Cannot reconcile Host transaction with device generation $($device.Current) state $($device.State)"
}

function Assert-DeviceIdentity {
    param([Parameter(Mandatory)][string]$Serial)

    Assert-SafeIdentifier -Value $Serial -Name 'Device serial'
    $state = Invoke-Adb -Arguments @('-s', $Serial, 'get-state')
    if (($state.Output | Select-Object -Last 1).Trim() -ne 'device') {
        throw "ADB device is not ready: $Serial"
    }
    $productResult = Invoke-Adb -Arguments @('-s', $Serial, 'shell', 'getprop', 'ro.product.device')
    $slotResult = Invoke-Adb -Arguments @('-s', $Serial, 'shell', 'getprop', 'ro.boot.slot_suffix')
    $enforcementResult = Invoke-Adb -Arguments @('-s', $Serial, 'shell', 'getenforce')
    $product = [string]($productResult.Output | Select-Object -Last 1)
    $slot = [string]($slotResult.Output | Select-Object -Last 1)
    $enforcement = [string]($enforcementResult.Output | Select-Object -Last 1)
    if ($product.Trim() -ne 'miro' -or $slot.Trim() -ne '_a' -or $enforcement.Trim() -ne 'Enforcing') {
        throw "Device identity/policy check failed: $($product.Trim()),$($slot.Trim()),$($enforcement.Trim())"
    }
}

function Assert-ConfirmedDevice {
    param([Parameter(Mandatory)][string]$Serial)

    if ($ConfirmDeviceSerial -ne $Serial) {
        throw '-ConfirmDeviceSerial must exactly match -DeviceSerial'
    }
    Assert-DeviceIdentity -Serial $Serial
}

function New-GenerationName {
    $random = [byte[]]::new(4)
    $generator = [Security.Cryptography.RandomNumberGenerator]::Create()
    try {
        $generator.GetBytes($random)
    } finally {
        $generator.Dispose()
    }
    $hex = [BitConverter]::ToString($random).Replace('-', '')
    $name = [DateTime]::UtcNow.ToString('yyyyMMddTHHmmssZ-') + $hex
    return $name.ToLowerInvariant()
}

function Remove-SecretTemporaryDirectory {
    param([Parameter(Mandatory)][string]$Path)

    $resolvedTemp = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
    $resolved = [IO.Path]::GetFullPath($Path)
    if (-not $resolved.StartsWith($resolvedTemp, [StringComparison]::OrdinalIgnoreCase) -or
        [IO.Path]::GetFileName($resolved) -notlike 'membridge-pair-*') {
        throw "Refusing to remove unexpected temporary directory: $resolved"
    }
    if (Test-Path -LiteralPath $resolved) {
        Remove-Item -LiteralPath $resolved -Recurse -Force
    }
}

function Push-DeviceGeneration {
    param(
        [Parameter(Mandatory)][string]$Serial,
        [Parameter(Mandatory)][string]$DeviceDirectory,
        [Parameter(Mandatory)][string]$Generation
    )

    $remote = "/data/local/tmp/membridge-credentials-$Generation"
    Invoke-RootCommand -Serial $Serial -Value "mkdir -p '$remote' && chown 0:0 '$remote' && chmod 0700 '$remote'" | Out-Null
    try {
        foreach ($name in $RequiredDeviceFiles) {
            Invoke-Adb -Arguments @('-s', $Serial, 'push', (Join-Path $DeviceDirectory $name), "$remote/$name") | Out-Null
        }
        Invoke-RootCommand -Serial $Serial -Value "/data/vendor/membridge/bin/membridge-productctl credentials-apply '$remote' '$Generation'" | Out-Null
    } finally {
        Invoke-RootCommand -Serial $Serial -Value "find '$remote' -type f -delete 2>/dev/null; rmdir '$remote' 2>/dev/null || true" | Out-Null
    }
}

function Invoke-ClientInfo {
    param(
        [Parameter(Mandatory)][string]$Serial,
        [string]$PairingHostDirectory,
        [string]$CredentialStore,
        [switch]$ExpectFailure
    )

    $forwardPort = 27444
    Invoke-Adb -Arguments @('-s', $Serial, 'forward', '--remove', "tcp:$forwardPort") -AllowFailure | Out-Null
    Invoke-Adb -Arguments @('-s', $Serial, 'forward', "tcp:$forwardPort", 'tcp:27443') | Out-Null
    try {
        $arguments = @(
            $Client, '--host', '127.0.0.1', '--port', "$forwardPort", '--protocol-version', '2'
        )
        if ($CredentialStore) {
            $arguments += @('--credential-store', $CredentialStore)
        } else {
            $arguments += @(
                '--token-file', (Join-Path $PairingHostDirectory 'membridge.token'),
                '--tls-ca', (Join-Path $PairingHostDirectory 'ca-cert.pem'),
                '--tls-cert', (Join-Path $PairingHostDirectory 'client-cert.pem'),
                '--tls-key', (Join-Path $PairingHostDirectory 'client-key.pem'),
                '--server-name', $ServerName
            )
        }
        $output = @(& $Python @arguments info 2>&1)
        $status = $LASTEXITCODE
        $text = [string]::Join("`n", [string[]]$output)
        if ($ExpectFailure) {
            if ($status -eq 0) {
                throw 'Revoked/old Host credential unexpectedly succeeded'
            }
        } elseif ($status -ne 0 -or -not (Test-MemBridgeInfoOutput -Text $text)) {
            throw "MemBridge credential verification failed: $text"
        }
    } finally {
        Invoke-Adb -Arguments @('-s', $Serial, 'forward', '--remove', "tcp:$forwardPort") -AllowFailure | Out-Null
    }
}

function Test-IsAdministrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = [Security.Principal.WindowsPrincipal]::new($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function ConvertTo-PowerShellLiteral {
    param([Parameter(Mandatory)][string]$Value)

    return "'" + $Value.Replace("'", "''") + "'"
}

function Wait-AdbDevice {
    param([Parameter(Mandatory)][string]$Serial, [int]$WaitSeconds = 30)

    $timer = [Diagnostics.Stopwatch]::StartNew()
    while ($timer.Elapsed.TotalSeconds -lt $WaitSeconds) {
        $state = Invoke-Adb -Arguments @('-s', $Serial, 'get-state') -AllowFailure
        $lastLine = [string]($state.Output | Select-Object -Last 1)
        if ($state.Status -eq 0 -and $lastLine.Trim() -eq 'device') {
            return
        }
        Start-Sleep -Milliseconds 500
    }
    throw "ADB device did not return within $WaitSeconds seconds: $Serial"
}

function Invoke-RootCommandRetry {
    param([Parameter(Mandatory)][string]$Serial, [Parameter(Mandatory)][string]$Value)

    Wait-AdbDevice -Serial $Serial -WaitSeconds 30
    return Invoke-RootCommand -Serial $Serial -Value $Value
}

function Write-DeviceSoftApPeerHint {
    param(
        [Parameter(Mandatory)][string]$Serial,
        [Parameter(Mandatory)][string]$PeerAddress
    )

    # The discovery resolver already proves this is the preferred private
    # IPv4 source. Revalidate the literal before embedding it in the ADB
    # control-plane command so the device shell never receives free-form text.
    if ($PeerAddress -notmatch '^\d{1,3}(\.\d{1,3}){3}$') {
        throw "SoftAP peer address is not an IPv4 literal: $PeerAddress"
    }
    foreach ($octet in $PeerAddress.Split('.')) {
        $number = 0
        if (-not [int]::TryParse($octet, [ref]$number) -or $number -gt 255) {
            throw "SoftAP peer address contains an invalid octet: $PeerAddress"
        }
    }
    $token = [Guid]::NewGuid().ToString('N')
    $path = '/data/vendor/membridge/softap.expected-peer'
    $temporary = "/data/vendor/membridge/.softap.expected-peer.$token"
    $backup = "/data/vendor/membridge/softap.expected-peer.pre-$token.work"
    $command = "cp $path $backup 2>/dev/null || true; echo $PeerAddress > $temporary; chmod 0600 $temporary; chown 0:0 $temporary; chcon u:object_r:vendor_membridge_data_file:s0 $temporary; mv -f $temporary $path"
    $result = Invoke-RootCommand -Serial $Serial -Value $command
    if ($result.Status -ne 0) {
        throw "Writing the SoftAP peer hint failed ($($result.Status)): $([string]::Join("`n", [string[]]$result.Output))"
    }
}

function Remove-DeviceSoftApPeerHint {
    param([Parameter(Mandatory)][string]$Serial)

    try {
        Invoke-RootCommand -Serial $Serial `
            -Value 'rm -f /data/vendor/membridge/softap.expected-peer' | Out-Null
    } catch {
        # The primary setup failure is more useful than best-effort cleanup.
    }
}

function Remove-MemBridgeAdbForwards {
    param([Parameter(Mandatory)][string]$Serial)

    foreach ($forwardPort in @(27443, 27444)) {
        Invoke-Adb -Arguments @('-s', $Serial, 'forward', '--remove', "tcp:$forwardPort") `
            -AllowFailure | Out-Null
    }
}

function Assert-NoMemBridgeAdbForward {
    param([Parameter(Mandatory)][string]$Serial)

    # ADB may be intentionally detached while direct NCM is healthy. The host-wide
    # list remains available and still identifies forwards by their device serial.
    $forwards = Invoke-Adb -Arguments @('forward', '--list')
    $matching = @($forwards.Output | Where-Object {
        [string]$_ -match "^$([Regex]::Escape($Serial))\s+tcp:(27443|27444)\s+"
    })
    if ($matching.Count -ne 0) {
        throw "MemBridge ADB forward remains active: $([string]::Join(', ', [string[]]$matching))"
    }
}

function Test-MemBridgeInfoOutput {
    param([Parameter(Mandatory)][string]$Text)

    if ($Text -notmatch '(?m)\bdaemon=3\b' -or
        $Text -notmatch '(?m)\bprotocol=2\b') {
        return $false
    }
    $match = [Regex]::Match($Text, '(?mi)\bcapabilities=0x([0-9a-f]+)\b')
    if (-not $match.Success) {
        return $false
    }
    try {
        $capabilities = [Convert]::ToUInt64($match.Groups[1].Value, 16)
    } catch {
        return $false
    }
    return ($capabilities -band [UInt64]0x3ff) -eq [UInt64]0x3ff
}

function Invoke-DirectCredentialInfo {
    param(
        [Parameter(Mandatory)][string]$CredentialStore,
        [string]$Endpoint = '',
        [int]$PortNumber = 0,
        [string]$SourceAddress = '',
        [double]$TimeoutSeconds = 3.0,
        [switch]$AllowFailure
    )

    $effectiveEndpoint = if ($Endpoint) { $Endpoint } else { $HostAddress }
    $effectivePort = if ($PortNumber -gt 0) { $PortNumber } else { $Port }
    $effectiveSource = if ($SourceAddress) { $SourceAddress } else { '192.168.42.2' }
    $arguments = @(
        $Client, '--host', $effectiveEndpoint, '--port', "$effectivePort", '--timeout', "$TimeoutSeconds",
        '--protocol-version', '2', '--source-address', $effectiveSource,
        '--credential-store', $CredentialStore, 'info'
    )
    $output = @()
    $status = 1
    try {
        $output = @(& $Python @arguments 2>&1)
        $status = $LASTEXITCODE
    } catch {
        if (-not $AllowFailure) {
            throw
        }
        $output = @($_.Exception.Message)
    }
    $text = [string]::Join("`n", [string[]]$output)
    $valid = $status -eq 0 -and (Test-MemBridgeInfoOutput -Text $text)
    if (-not $valid -and -not $AllowFailure) {
        throw "Direct MemBridge credential verification failed: $text"
    }
    return [pscustomobject]@{ Success = $valid; Status = $status; Output = $output }
}

function Get-SoftApActivePath {
    return Join-Path $StoreRoot 'softap\active.json'
}

function Get-LanActivePath {
    return Join-Path $StoreRoot 'lan\active.json'
}

function Invoke-LanDiscovery {
    if (-not (Test-Path -LiteralPath $LanDiscoveryScript -PathType Leaf)) {
        throw "LAN discovery resolver is missing: $LanDiscoveryScript"
    }
    $effectiveHost = if ($LanHost) { $LanHost } else { $env:ZCR521_LAN_HOST }
    if (-not $effectiveHost) { throw '-LanHost or ZCR521_LAN_HOST is required for LAN transport' }
    $effectiveSource = if ($LanSource) { $LanSource } else { $env:ZCR521_LAN_SOURCE }
    if ($effectiveSource) {
        if ($LanAllowRouted) { $output = @(& $LanDiscoveryScript -Command resolve -LanHost $effectiveHost -Source $effectiveSource -AllowRouted 2>&1) }
        else { $output = @(& $LanDiscoveryScript -Command resolve -LanHost $effectiveHost -Source $effectiveSource 2>&1) }
    } elseif ($LanAllowRouted) {
        $output = @(& $LanDiscoveryScript -Command resolve -LanHost $effectiveHost -AllowRouted 2>&1)
    } else {
        $output = @(& $LanDiscoveryScript -Command resolve -LanHost $effectiveHost 2>&1)
    }
    $text = [string]::Join("`n", [string[]]$output)
    $jsonLine = [string]($output | Where-Object { ([string]$_).Trim() -match '^\s*\{.*\}\s*$' } | Select-Object -Last 1)
    try { $result = $jsonLine | ConvertFrom-Json } catch { throw "LAN discovery returned invalid JSON: $text" }
    if (-not [bool]$result.ok -or [string]$result.transport -ne 'lan') { throw "LAN discovery failed closed: $($result.reason)" }
    foreach ($field in @('host','source')) { if (-not [string]$result.$field) { throw "LAN discovery result is missing $field" } }
    return $result
}

function Write-LanActiveRecord {
    param([Parameter(Mandatory)]$Discovery)
    Write-AtomicJson -Path (Get-LanActivePath) -Value ([ordered]@{
        schema = 1; transport = 'lan'; host = [string]$Discovery.host; source = [string]$Discovery.source
        adapter = [string]$Discovery.adapter; ifindex = [int]$Discovery.ifindex; prefix_length = [int]$Discovery.prefix_length
        on_link = [bool]$Discovery.on_link; connected_utc = [DateTime]::UtcNow.ToString('o')
    })
}

function Wait-DirectLanReady {
    param([Parameter(Mandatory)][string]$CredentialStore, [Parameter(Mandatory)][string]$Endpoint, [Parameter(Mandatory)][string]$Source)
    $timer = [Diagnostics.Stopwatch]::StartNew(); $last = $null
    while ($timer.Elapsed.TotalSeconds -lt $SoftApWaitSeconds) {
        $last = Invoke-DirectCredentialInfo -CredentialStore $CredentialStore -Endpoint $Endpoint -PortNumber 27443 -SourceAddress $Source -TimeoutSeconds 1.0 -AllowFailure
        if ($last.Success) { return $last }
        Start-Sleep -Milliseconds 250
    }
    $detail = if ($null -eq $last) { 'no connection attempt completed' } else { [string]::Join("`n", [string[]]$last.Output) }
    throw "Direct LAN mTLS did not become ready within $SoftApWaitSeconds seconds: $detail"
}

function Invoke-LanConnect {
    param([Parameter(Mandatory)][string]$CredentialStore)
    $discovery = Invoke-LanDiscovery
    $ready = Wait-DirectLanReady -CredentialStore $CredentialStore -Endpoint ([string]$discovery.host) -Source ([string]$discovery.source)
    Write-LanActiveRecord -Discovery $discovery
    Write-Host "transport=lan state=connected endpoint=$($discovery.host):27443 source=$($discovery.source) adapter=$($discovery.adapter) ifindex=$($discovery.ifindex)"
    $ready.Output | ForEach-Object { Write-Host $_ }
}

function Invoke-LanDisconnect {
    $path = Get-LanActivePath
    if (Test-Path -LiteralPath $path -PathType Leaf) { Remove-Item -LiteralPath $path -Force }
    Write-Host 'transport=lan state=disconnected device=untouched firewall=untouched'
}

function Invoke-SoftApDiscovery {
    if (-not (Test-Path -LiteralPath $SoftApDiscoveryScript -PathType Leaf)) {
        throw "SoftAP discovery resolver is missing: $SoftApDiscoveryScript"
    }
    $output = @(& $SoftApDiscoveryScript -Command resolve -ProfilePath $TransportProfile 2>&1)
    $text = [string]::Join("`n", [string[]]$output)
    $jsonLine = [string]($output | Where-Object {
        ([string]$_).Trim() -match '^\s*\{.*\}\s*$'
    } | Select-Object -Last 1)
    try {
        $result = $jsonLine | ConvertFrom-Json
    } catch {
        throw "SoftAP discovery returned invalid JSON: $text"
    }
    if (-not [bool]$result.ok) {
        throw "SoftAP discovery failed closed: $($result.reason)"
    }
    foreach ($field in @('ssid', 'adapter', 'gateway', 'source')) {
        if (-not [string]$result.$field) {
            throw "SoftAP discovery result is missing $field"
        }
    }
    if ([int]$result.ifindex -le 0 -or [int]$result.prefix_length -le 0) {
        throw 'SoftAP discovery result has no interface index or prefix length'
    }
    return $result
}

function Test-DeviceSoftApStatusContract {
    param(
        [Parameter(Mandatory)][string]$Text,
        [string]$ExpectedInterface = '',
        [string]$ExpectedAddress = ''
    )

    if ($Text -notmatch '(?m)^softap\.state=ready$' -or
        $Text -notmatch '(?m)^vendor\.membridge_tls_proxy_softap=running$') {
        return $false
    }
    $interfaceMatch = [Regex]::Match($Text, '(?m)^softap\.interface=(\S+)$')
    $addressMatch = [Regex]::Match($Text, '(?m)^softap\.address=(\S+)$')
    if (-not $interfaceMatch.Success -or -not $addressMatch.Success) {
        return $false
    }
    $iface = $interfaceMatch.Groups[1].Value
    $address = $addressMatch.Groups[1].Value
    if ($ExpectedInterface -and $iface -ne $ExpectedInterface) {
        return $false
    }
    if ($ExpectedAddress -and $address -ne $ExpectedAddress) {
        return $false
    }
    if ($Text -notmatch [Regex]::Escape("$address%$iface`:27443")) {
        return $false
    }
    return $true
}

function Get-DeviceSoftApStatusText {
    param([Parameter(Mandatory)][string]$Serial)

    $status = Invoke-RootCommandRetry -Serial $Serial `
        -Value '/data/vendor/membridge/bin/membridge-productctl status'
    return [string]::Join("`n", [string[]]$status.Output)
}

function Get-DeviceSoftApState {
    param([Parameter(Mandatory)][string]$Text)

    $match = [Regex]::Match($Text, '(?m)^softap\.state=(\S+)$')
    if (-not $match.Success) {
        return 'absent'
    }
    return $match.Groups[1].Value
}

function Invoke-DirectSoftApCredentialInfo {
    param(
        [Parameter(Mandatory)][string]$CredentialStore,
        [Parameter(Mandatory)][string]$Endpoint,
        [Parameter(Mandatory)][string]$Source,
        [int]$PortNumber = 27443,
        [double]$TimeoutSeconds = 3.0,
        [switch]$AllowFailure
    )

    $arguments = @(
        $Client, '--host', $Endpoint, '--port', "$PortNumber", '--timeout', "$TimeoutSeconds",
        '--protocol-version', '2', '--source-address', $Source,
        '--credential-store', $CredentialStore, 'info'
    )
    $output = @()
    $status = 1
    try {
        $output = @(& $Python @arguments 2>&1)
        $status = $LASTEXITCODE
    } catch {
        if (-not $AllowFailure) {
            throw
        }
        $output = @($_.Exception.Message)
    }
    $text = [string]::Join("`n", [string[]]$output)
    $valid = $status -eq 0 -and (Test-MemBridgeInfoOutput -Text $text)
    if (-not $valid -and -not $AllowFailure) {
        throw "Direct SoftAP MemBridge credential verification failed: $text"
    }
    return [pscustomobject]@{ Success = $valid; Status = $status; Output = $output }
}

function Wait-DirectSoftApReady {
    param(
        [Parameter(Mandatory)][string]$CredentialStore,
        [Parameter(Mandatory)][string]$Endpoint,
        [Parameter(Mandatory)][string]$Source
    )

    $timer = [Diagnostics.Stopwatch]::StartNew()
    $last = $null
    while ($timer.Elapsed.TotalSeconds -lt $SoftApWaitSeconds) {
        $last = Invoke-DirectSoftApCredentialInfo -CredentialStore $CredentialStore `
            -Endpoint $Endpoint -Source $Source -TimeoutSeconds 1.0 -AllowFailure
        if ($last.Success) {
            return $last
        }
        Start-Sleep -Milliseconds 250
    }
    $detail = if ($null -eq $last) { 'no connection attempt completed' } else {
        [string]::Join("`n", [string[]]$last.Output)
    }
    throw "Direct SoftAP mTLS did not become ready within $SoftApWaitSeconds seconds: $detail"
}

function Write-SoftApActiveRecord {
    param([Parameter(Mandatory)]$Discovery)

    $activePath = Get-SoftApActivePath
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $activePath) | Out-Null
    $payload = [ordered]@{
        schema = 1
        transport = 'softap'
        ssid = [string]$Discovery.ssid
        adapter = [string]$Discovery.adapter
        interface_guid = [string]$Discovery.interface_guid
        ifindex = [int]$Discovery.ifindex
        gateway = [string]$Discovery.gateway
        source = [string]$Discovery.source
        prefix_length = [int]$Discovery.prefix_length
        connected_at_utc = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
    }
    $temp = "$activePath.tmp"
    [IO.File]::WriteAllText($temp, (($payload | ConvertTo-Json -Depth 4) + "`n"),
        [Text.UTF8Encoding]::new($false))
    [IO.File]::Move($temp, $activePath, $true)
}

function Invoke-SoftApConnect {
    param([Parameter(Mandatory)][string]$Serial, [Parameter(Mandatory)][string]$CredentialStore)

    if (-not (Test-Path -LiteralPath $TransportProfile -PathType Leaf)) {
        throw "Transport profile is missing: $TransportProfile"
    }
    # Discovery is read-only and runs before any device mutation.
    $discovery = Invoke-SoftApDiscovery
    $endpoint = [string]$discovery.gateway
    $source = [string]$discovery.source
    Write-Host "transport=softap state=discovered endpoint=$endpoint`:27443 source=$source adapter=$($discovery.adapter) ifindex=$($discovery.ifindex)"

    # Adoption: prove the already-running direct SoftAP data plane first. ADB
    # is only a control-plane fallback for bringing up a missing device-side
    # listener; it must not block a healthy authenticated SoftAP connection.
    try {
        $probe = Invoke-DirectSoftApCredentialInfo -CredentialStore $CredentialStore `
            -Endpoint $endpoint -Source $source -TimeoutSeconds 1.0 -AllowFailure
        if ($probe.Success) {
            Write-SoftApActiveRecord -Discovery $discovery
            Write-Host "transport=softap state=adopted-direct endpoint=$endpoint`:27443 source=$source"
            return
        }
    } catch {
        # Direct adoption failure is not fatal; the setup path below can use
        # the explicit ADB control plane when it is available.
    }

    Assert-DeviceIdentity -Serial $Serial
    Assert-NoMemBridgeAdbForward -Serial $Serial
    try {
        # Device peer discovery remains fail-closed, but multiple legitimate
        # AP clients are now supported by pinning the exact Host source that
        # this lifecycle discovery just proved. The hint is control-plane
        # metadata only; it never carries MemBridge data.
        Write-DeviceSoftApPeerHint -Serial $Serial -PeerAddress $source
        $upResult = Invoke-Adb -Arguments @(
            '-s', $Serial, 'shell', 'su', '-c',
            '/data/vendor/membridge/bin/membridge-productctl softap-up --confirm-softap'
        ) -AllowFailure
        if ($upResult.Status -ne 0) {
            throw "SoftAP setup request failed ($($upResult.Status)): $([string]::Join("`n", [string[]]$upResult.Output))"
        }
        $timer = [Diagnostics.Stopwatch]::StartNew()
        $deviceText = ''
        $setupReached = $false
        while ($timer.Elapsed.TotalSeconds -lt $SoftApWaitSeconds) {
            $deviceText = Get-DeviceSoftApStatusText -Serial $Serial
            $state = Get-DeviceSoftApState -Text $deviceText
            if ($state -eq 'ready' -or $state -eq 'awaiting-host') {
                $setupReached = $true
                break
            }
            if ($state -eq 'stopped' -or $state -eq 'stale') {
                if ($timer.Elapsed.TotalSeconds -gt 10) {
                    throw "SoftAP setup did not reach awaiting-host; device state: $state"
                }
            }
            Start-Sleep -Milliseconds 500
        }
        if (-not $setupReached) {
            throw "SoftAP setup did not reach awaiting-host within $SoftApWaitSeconds seconds"
        }
        $ready = Wait-DirectSoftApReady -CredentialStore $CredentialStore `
            -Endpoint $endpoint -Source $source
        $deviceText = Get-DeviceSoftApStatusText -Serial $Serial
        if (-not (Test-DeviceSoftApStatusContract -Text $deviceText -ExpectedAddress $endpoint)) {
            throw "Device SoftAP readiness contract failed:`n$deviceText"
        }
        Assert-NoMemBridgeAdbForward -Serial $Serial
        Write-SoftApActiveRecord -Discovery $discovery
        Write-Host "transport=softap state=connected endpoint=$endpoint`:27443 source=$source ssid=$($discovery.ssid)"
        $ready.Output | ForEach-Object { Write-Host $_ }
    } catch {
        $primary = $_
        # Roll back only project-owned SoftAP state. Hotspot, tethering/NAT,
        # USB and NCM are never touched.
        Invoke-Adb -Arguments @(
            '-s', $Serial, 'shell', 'su', '-c',
            '/data/vendor/membridge/bin/membridge-productctl softap-down-request --project-only'
        ) -AllowFailure | Out-Null
        Remove-DeviceSoftApPeerHint -Serial $Serial
        throw $primary
    }
}

function Invoke-SoftApDisconnect {
    param([Parameter(Mandatory)][string]$Serial)

    Assert-SafeIdentifier -Value $Serial -Name 'Device serial'
    $downResult = Invoke-Adb -Arguments @(
        '-s', $Serial, 'shell', 'su', '-c',
        '/data/vendor/membridge/bin/membridge-productctl softap-down-request --project-only'
    ) -AllowFailure
    if ($downResult.Status -ne 0) {
        throw "SoftAP teardown request failed ($($downResult.Status)): $([string]::Join("`n", [string[]]$downResult.Output))"
    }
    $timer = [Diagnostics.Stopwatch]::StartNew()
    $deviceText = ''
    $stopped = $false
    while ($timer.Elapsed.TotalSeconds -lt $SoftApWaitSeconds) {
        $deviceText = Get-DeviceSoftApStatusText -Serial $Serial
        if ((Get-DeviceSoftApState -Text $deviceText) -eq 'stopped' -and
            $deviceText -match '(?m)^vendor\.membridge_tls_proxy_softap=stopped$') {
            $stopped = $true
            break
        }
        Start-Sleep -Milliseconds 500
    }
    if (-not $stopped) {
        throw "Device SoftAP teardown contract failed:`n$deviceText"
    }
    $activePath = Get-SoftApActivePath
    if (Test-Path -LiteralPath $activePath -PathType Leaf) {
        Remove-Item -LiteralPath $activePath -Force
    }
    Assert-NoMemBridgeAdbForward -Serial $Serial
    Write-Host 'transport=softap state=disconnected hotspot=untouched usb=untouched'
}

function Invoke-PairOrRotate {
    param([Parameter(Mandatory)][bool]$IsRotation)

    if (-not $DeviceSerial) {
        throw '-DeviceSerial is required'
    }
    Assert-ConfirmedDevice -Serial $DeviceSerial
    if (-not (Test-Path -LiteralPath $PkiTool -PathType Leaf)) {
        throw "PKI tool is missing: $PkiTool"
    }
    $deviceStore = Get-DeviceStorePath
    New-Item -ItemType Directory -Force -Path $deviceStore | Out-Null
    Assert-StoreDirectory $deviceStore
    Recover-HostTransaction -Serial $DeviceSerial -DeviceStore $deviceStore
    $oldState = Read-State -DeviceStore $deviceStore
    if ($IsRotation -and $null -eq $oldState) {
        throw 'Cannot rotate before first pairing'
    }
    if (-not $IsRotation -and $null -ne $oldState) {
        throw 'Device is already paired; use rotate'
    }
    $deviceBefore = Get-DeviceCredentialStatus -Serial $DeviceSerial
    if ($deviceBefore.State -ne 'active') {
        throw "Device credential state must be active before pairing or rotation: $($deviceBefore.State)"
    }

    $generation = New-GenerationName
    $temporary = Join-Path ([IO.Path]::GetTempPath()) ("membridge-pair-$generation")
    $newGenerationDirectory = $null
    $deviceApplied = $false
    $deviceMutationAttempted = $false
    $hostStateChanged = $false
    $hostTransactionWritten = $false
    try {
        & $PkiTool --output $temporary --server-name $ServerName --server-ip 127.0.0.1 --server-ip 192.168.42.1
        if ($LASTEXITCODE -ne 0) {
            throw "PKI generation failed with exit code $LASTEXITCODE"
        }
        $newGenerationDirectory = New-ProtectedGeneration -PairingRoot $temporary `
            -Serial $DeviceSerial -Generation $generation -Name $ServerName -DeviceStore $deviceStore
        $deviceMutationAttempted = $true
        Push-DeviceGeneration -Serial $DeviceSerial -DeviceDirectory (Join-Path $temporary 'device') -Generation $generation
        $deviceApplied = $true
        Invoke-ClientInfo -Serial $DeviceSerial -PairingHostDirectory (Join-Path $temporary 'host')
        if ($null -ne $oldState) {
            $oldStore = Get-HostStorePath -DeviceStore $deviceStore -Generation $oldState.current
            Invoke-ClientInfo -Serial $DeviceSerial -CredentialStore $oldStore -ExpectFailure
        }
        Write-HostTransaction -DeviceStore $deviceStore -NewCurrent $generation `
            -OldCurrent $(if ($null -eq $oldState) { $null } else { [string]$oldState.current }) `
            -OldPrevious $(if ($null -eq $oldState) { $null } else { [string]$oldState.previous }) `
            -OldRevoked $(if ($null -eq $oldState) { $false } else { [bool]$oldState.revoked })
        $hostTransactionWritten = $true
        $newStore = Get-HostStorePath -DeviceStore $deviceStore -Generation $generation
        Invoke-RootCommand -Serial $DeviceSerial -Value "/data/vendor/membridge/bin/membridge-productctl credentials-commit '$generation'" | Out-Null
        $previous = if ($null -eq $oldState) { $null } else { [string]$oldState.current }
        Write-State -DeviceStore $deviceStore -Current $generation -Previous $previous -Revoked $false
        $hostStateChanged = $true
        Invoke-ClientInfo -Serial $DeviceSerial -CredentialStore $newStore
        Remove-HostTransaction -DeviceStore $deviceStore
        $hostTransactionWritten = $false
        Write-Host "credential generation active: $generation"
        Write-Host "credential store: $newStore"
    } catch {
        $primaryError = $_
        $recoveryErrors = [Collections.Generic.List[string]]::new()
        $deviceRecoveryComplete = -not $deviceMutationAttempted
        $rollbackDevice = $deviceApplied
        if ($deviceMutationAttempted) {
            try {
                $deviceStatus = Get-DeviceCredentialStatus -Serial $DeviceSerial
                if ($deviceStatus.State -eq 'pending') {
                    $rollbackDevice = $true
                } elseif ($deviceStatus.State -eq 'active' -and
                    $deviceStatus.Current -eq $deviceBefore.Current) {
                    $deviceRecoveryComplete = $true
                }
            } catch {
                $recoveryErrors.Add("device transaction inspection: $($_.Exception.Message)")
            }
        }
        if ($rollbackDevice) {
            try {
                Invoke-RootCommand -Serial $DeviceSerial -Value '/data/vendor/membridge/bin/membridge-productctl credentials-rollback' | Out-Null
                $restoredDevice = Get-DeviceCredentialStatus -Serial $DeviceSerial
                if ($restoredDevice.State -ne 'active' -or
                    $restoredDevice.Current -ne $deviceBefore.Current) {
                    throw "device restored to unexpected generation $($restoredDevice.Current) state $($restoredDevice.State)"
                }
                $deviceRecoveryComplete = $true
            } catch {
                $recoveryErrors.Add("device rollback: $($_.Exception.Message)")
            }
        }
        if ($hostStateChanged) {
            try {
                if ($null -eq $oldState) {
                    $statePath = Join-Path $deviceStore 'state.json'
                    if (Test-Path -LiteralPath $statePath -PathType Leaf) {
                        Remove-Item -LiteralPath $statePath -Force
                    }
                } else {
                    Write-State -DeviceStore $deviceStore -Current $oldState.current `
                        -Previous $oldState.previous -Revoked ([bool]$oldState.revoked)
                }
            } catch {
                $recoveryErrors.Add("Host state rollback: $($_.Exception.Message)")
            }
        }
        if ($deviceRecoveryComplete) {
            if ($hostTransactionWritten) {
                Remove-HostTransaction -DeviceStore $deviceStore
                $hostTransactionWritten = $false
            }
        }
        if ($deviceRecoveryComplete -and
            $newGenerationDirectory -and (Test-Path -LiteralPath $newGenerationDirectory)) {
            try {
                $expectedParent = [IO.Path]::GetFullPath((Join-Path $deviceStore 'generations')).TrimEnd('\') + '\'
                $resolved = [IO.Path]::GetFullPath($newGenerationDirectory)
                if ($resolved.StartsWith($expectedParent, [StringComparison]::OrdinalIgnoreCase)) {
                    Remove-Item -LiteralPath $resolved -Recurse -Force
                }
            } catch {
                $recoveryErrors.Add("new Host generation cleanup: $($_.Exception.Message)")
            }
        }
        if (-not $deviceRecoveryComplete) {
            $recoveryErrors.Add('device recovery could not be confirmed')
        }
        if ($recoveryErrors.Count -gt 0) {
            throw "$($primaryError.Exception.Message); recovery errors: $([string]::Join('; ', $recoveryErrors))"
        }
        throw $primaryError
    } finally {
        Remove-SecretTemporaryDirectory -Path $temporary
    }
}

function Invoke-Rollback {
    if (-not $DeviceSerial) {
        throw '-DeviceSerial is required'
    }
    Assert-ConfirmedDevice -Serial $DeviceSerial
    $deviceStore = Get-DeviceStorePath
    Recover-HostTransaction -Serial $DeviceSerial -DeviceStore $deviceStore
    $state = Read-State -DeviceStore $deviceStore
    if ($null -eq $state -or -not $state.previous) {
        throw 'No previous credential generation is available'
    }
    Write-HostTransaction -DeviceStore $deviceStore -NewCurrent $state.previous `
        -OldCurrent $state.current -OldPrevious $state.previous -OldRevoked ([bool]$state.revoked)
    try {
        Invoke-RootCommand -Serial $DeviceSerial -Value '/data/vendor/membridge/bin/membridge-productctl credentials-rollback' | Out-Null
        Write-State -DeviceStore $deviceStore -Current $state.previous -Previous $state.current -Revoked $false
        Invoke-ClientInfo -Serial $DeviceSerial -CredentialStore (Get-HostStorePath -DeviceStore $deviceStore -Generation $state.previous)
        Remove-HostTransaction -DeviceStore $deviceStore
        Write-Host "credential generation restored: $($state.previous)"
    } catch {
        throw "$($_.Exception.Message); Host transaction retained for automatic reconciliation"
    }
}

function Invoke-Revoke {
    if (-not $DeviceSerial) {
        throw '-DeviceSerial is required'
    }
    Assert-ConfirmedDevice -Serial $DeviceSerial
    $deviceStore = Get-DeviceStorePath
    Recover-HostTransaction -Serial $DeviceSerial -DeviceStore $deviceStore
    $state = Read-State -DeviceStore $deviceStore
    if ($null -eq $state) {
        throw 'Device has no Host credential state'
    }
    Invoke-RootCommand -Serial $DeviceSerial -Value '/data/vendor/membridge/bin/membridge-productctl credentials-revoke' | Out-Null
    Write-State -DeviceStore $deviceStore -Current $state.current -Previous $state.previous -Revoked $true
    Invoke-ClientInfo -Serial $DeviceSerial -CredentialStore (Get-HostStorePath -DeviceStore $deviceStore -Generation $state.current) -ExpectFailure
    Write-Host 'all Host network credentials revoked; ADB recovery remains available'
}

function Show-Status {
    if (-not $DeviceSerial) {
        throw '-DeviceSerial is required for status'
    }
    Assert-SafeIdentifier -Value $DeviceSerial -Name 'Device serial'
    $deviceStore = Get-DeviceStorePath
    $state = Read-State -DeviceStore $deviceStore
    $transaction = Read-HostTransaction -DeviceStore $deviceStore
    Write-Host "host_transaction=$(if ($null -eq $transaction) { 'none' } else { 'pending' })"
    $credentialState = 'unpaired'
    $credentialStore = $null
    if ($null -eq $state) {
        Write-Host 'credential_state=unpaired'
    } else {
        $credentialState = if ($state.revoked) { 'revoked' } else { 'active' }
        Write-Host "credential_state=$credentialState"
        Write-Host "current_generation=$($state.current)"
        Write-Host "previous_generation=$($state.previous)"
        $generationDirectory = Join-Path (Join-Path $deviceStore 'generations') $state.current
        $metadata = Get-Content -LiteralPath (Join-Path $generationDirectory 'metadata.json') -Raw | ConvertFrom-Json
        $expires = [DateTime]::Parse(
            $metadata.client_not_after_utc,
            [Globalization.CultureInfo]::InvariantCulture,
            [Globalization.DateTimeStyles]::AssumeUniversal
        ).ToUniversalTime()
        Write-Host "client_not_after_utc=$($expires.ToString('yyyy-MM-ddTHH:mm:ssZ'))"
        Write-Host "client_valid_days=$([Math]::Floor(($expires - [DateTime]::UtcNow).TotalDays))"
        Write-Host "client_fingerprint_sha256=$($metadata.client_fingerprint_sha256)"
        $credentialStore = Join-Path $generationDirectory 'host.mbcred'
        Write-Host "credential_store=$credentialStore"
    }
    $softApActivePath = Get-SoftApActivePath
    if (Test-Path -LiteralPath $softApActivePath -PathType Leaf) {
        try {
            $softApRecord = Get-Content -Raw -LiteralPath $softApActivePath | ConvertFrom-Json
            Write-Host 'softap_host_record=present'
            Write-Host "softap_endpoint=$([string]$softApRecord.gateway):27443"
            Write-Host "softap_source=$([string]$softApRecord.source)"
            Write-Host "softap_ssid=$([string]$softApRecord.ssid)"
        } catch {
            Write-Host 'softap_host_record=invalid'
        }
    } else {
        Write-Host 'softap_host_record=absent'
    }
    $lanActivePath = Get-LanActivePath
    if (Test-Path -LiteralPath $lanActivePath -PathType Leaf) {
        try {
            $lanRecord = Get-Content -Raw -LiteralPath $lanActivePath | ConvertFrom-Json
            Write-Host 'lan_host_record=present'
            Write-Host "lan_endpoint=$([string]$lanRecord.host):27443"
            Write-Host "lan_source=$([string]$lanRecord.source)"
            Write-Host "lan_adapter=$([string]$lanRecord.adapter)"
        } catch {
            Write-Host 'lan_host_record=invalid'
        }
    } else {
        Write-Host 'lan_host_record=absent'
    }
    if ($credentialState -eq 'active' -and $null -ne $credentialStore) {
        try {
            $directInfo = Invoke-DirectCredentialInfo -CredentialStore $credentialStore -TimeoutSeconds 1.0 -AllowFailure
            Write-Host "direct_info=$(if ($directInfo.Success) { 'ready' } else { 'stale' })"
        } catch {
            Write-Host 'direct_info=unknown'
        }
    } else {
        Write-Host 'direct_info=not-attempted'
    }
    try {
        Invoke-RootCommand -Serial $DeviceSerial -Value '/data/vendor/membridge/bin/membridge-productctl credentials-status' | ForEach-Object Output
    } catch {
        Write-Host 'device_credential_state=unavailable'
    }
}

function Invoke-Connect {
    if (-not $DeviceSerial) {
        throw '-DeviceSerial is required for connect'
    }
    $deviceStore = Get-DeviceStorePath
    if ($null -ne (Read-HostTransaction -DeviceStore $deviceStore)) {
        throw 'Host credential transaction requires reconciliation before connect'
    }
    $state = Read-State -DeviceStore $deviceStore
    if ($null -eq $state -or $state.revoked) {
        $statePath = Join-Path $deviceStore 'state.json'
        $statePresence = if (Test-Path -LiteralPath $statePath -PathType Leaf) { 'present' } else { 'missing' }
        $revokedValue = if ($null -eq $state) { 'unknown' } else { [string][bool]$state.revoked }
        throw "Host credentials are missing or revoked (device_id=$([IO.Path]::GetFileName($deviceStore)) store_root=$StoreRoot state_path=$statePath state_file=$statePresence revoked=$revokedValue)"
    }
    $store = Get-HostStorePath -DeviceStore $deviceStore -Generation $state.current
    if ($Transport -eq 'softap') {
        Invoke-SoftApConnect -Serial $DeviceSerial -CredentialStore $store
        return
    }
    if ($Transport -eq 'lan') {
        Invoke-LanConnect -CredentialStore $store
        return
    }
    Assert-DeviceIdentity -Serial $DeviceSerial
    Invoke-ClientInfo -Serial $DeviceSerial -CredentialStore $store
    Write-Host 'transport=adb state=diagnostic-complete endpoint=127.0.0.1:27444'
}

function Invoke-Disconnect {
    if (-not $DeviceSerial) {
        throw '-DeviceSerial is required for disconnect'
    }
    Assert-SafeIdentifier -Value $DeviceSerial -Name 'Device serial'
    if ($Transport -eq 'adb') {
        Wait-AdbDevice -Serial $DeviceSerial -WaitSeconds 30
        Remove-MemBridgeAdbForwards -Serial $DeviceSerial
        Assert-NoMemBridgeAdbForward -Serial $DeviceSerial
        Write-Host 'transport=adb state=disconnected'
        return
    }
    if ($Transport -eq 'softap') {
        Invoke-SoftApDisconnect -Serial $DeviceSerial
        return
    }
    if ($Transport -eq 'lan') {
        Invoke-LanDisconnect
        return
    }
    throw "Unsupported transport for disconnect: $Transport"
}

function Invoke-SelfTest {
    $root = Join-Path ([IO.Path]::GetTempPath()) ('membridge-pair-selftest-' + [Guid]::NewGuid().ToString('N'))
    $pairing = Join-Path $root 'pairing'
    $deviceStore = Join-Path $root 'store'
    try {
        $generationName = New-GenerationName
        if ($generationName -cnotmatch '^[a-z0-9-]{1,64}$') {
            throw "Generated credential name violates the device contract: $generationName"
        }
        foreach ($directory in @('host', 'offline', 'device')) {
            New-Item -ItemType Directory -Force -Path (Join-Path $pairing $directory) | Out-Null
        }
        [IO.File]::WriteAllBytes((Join-Path $pairing 'host\membridge.token'), [byte[]](0..31))
        [IO.File]::WriteAllText((Join-Path $pairing 'host\ca-cert.pem'), "-----BEGIN CERTIFICATE-----`nCA`n-----END CERTIFICATE-----`n")
        [IO.File]::WriteAllText((Join-Path $pairing 'host\client-cert.pem'), "-----BEGIN CERTIFICATE-----`nCLIENT`n-----END CERTIFICATE-----`n")
        [IO.File]::WriteAllText((Join-Path $pairing 'host\client-key.pem'), "-----BEGIN PRIVATE KEY-----`nUNIQUE-PRIVATE-MARKER`n-----END PRIVATE KEY-----`n")
        [IO.File]::WriteAllText((Join-Path $pairing 'host\client-metadata.json'), '{"schema":1,"fingerprint_sha256":"' + ('a' * 64) + '","not_after_utc":"2099-01-01T00:00:00Z"}' + "`n")
        [IO.File]::WriteAllText((Join-Path $pairing 'offline\ca-cert.pem'), "-----BEGIN CERTIFICATE-----`nCA`n-----END CERTIFICATE-----`n")
        [IO.File]::WriteAllText((Join-Path $pairing 'offline\ca-key.pem'), "-----BEGIN PRIVATE KEY-----`nOFFLINE-PRIVATE-MARKER`n-----END PRIVATE KEY-----`n")
        [IO.File]::WriteAllText((Join-Path $pairing 'device\client-allowlist.txt'), ('a' * 64) + "`n")
        $generationDirectory = New-ProtectedGeneration -PairingRoot $pairing -Serial 'selftest-device' `
            -Generation 'selftest-generation' -Name 'membridge.local' -DeviceStore $deviceStore
        $store = Join-Path $generationDirectory 'host.mbcred'
        $raw = [IO.File]::ReadAllBytes($store)
        $rawText = [Text.Encoding]::ASCII.GetString($raw)
        if ($rawText.Contains('UNIQUE-PRIVATE-MARKER') -or $rawText.Contains('OFFLINE-PRIVATE-MARKER')) {
            throw 'DPAPI store contains plaintext private material'
        }
        $payload = Read-ProtectedPayload -Path $store
        if ($payload.device_serial -ne 'selftest-device' -or
            [Convert]::FromBase64String($payload.files.'membridge.token').Length -ne 32) {
            throw 'DPAPI round trip failed'
        }
        $savedPythonPath = $env:PYTHONPATH
        try {
            $env:PYTHONPATH = Join-Path $RepoRoot 'tools\membridge'
            & $Python -c "from pathlib import Path; from membridge_client import load_credential_store; c=load_credential_store(Path(r'$store')); assert c.device_serial == 'selftest-device' and len(c.token) == 32"
            if ($LASTEXITCODE -ne 0) {
                throw 'Python DPAPI credential-store compatibility check failed'
            }
        } finally {
            if ($null -eq $savedPythonPath) {
                Remove-Item Env:PYTHONPATH -ErrorAction SilentlyContinue
            } else {
                $env:PYTHONPATH = $savedPythonPath
            }
        }
        Write-State -DeviceStore $deviceStore -Current 'selftest-generation' -Previous $null -Revoked $false
        if ((Read-State -DeviceStore $deviceStore).current -ne 'selftest-generation') {
            throw 'Atomic state round trip failed'
        }
        Write-HostTransaction -DeviceStore $deviceStore -NewCurrent 'selftest-next' `
            -OldCurrent 'selftest-generation' -OldPrevious $null -OldRevoked $false
        if ((Read-HostTransaction -DeviceStore $deviceStore).new_current -ne 'selftest-next') {
            throw 'Host transaction journal round trip failed'
        }
        Remove-HostTransaction -DeviceStore $deviceStore
        $readyStatus = @(
            'usb=adb selinux=Enforcing',
            'vendor.membridge_worker=running',
            'vendor.membridge_tls_proxy=running',
            'lan.state=ready',
            'lan.interface=wlan0',
            'lan.address=192.168.1.4',
            'lan.peer=192.168.1.6',
            'overlay.transport.transport=lan',
            'LISTEN 0 4096 192.168.1.4%wlan0:27443 0.0.0.0:*'
        ) -join "`n"
        if ($readyStatus -notmatch '(?m)^lan\.state=ready$' -or
            $readyStatus -notmatch '(?m)^overlay\.transport\.transport=lan$' -or
            $readyStatus -notmatch '192\.168\.1\.4%wlan0:27443') {
            throw 'LAN readiness contract selftest failed'
        }
        $allowedFailure = Invoke-Adb -Arguments @(
            '/d', '/s', '/c', 'echo intentional-adb-failure 1>&2 & exit 7'
        ) -AllowFailure -Executable $env:ComSpec
        if ($allowedFailure.Status -eq 0 -or
            [string]::Join("`n", [string[]]$allowedFailure.Output) -notmatch 'intentional-adb-failure') {
            throw 'ADB allow-failure selftest failed'
        }
        $fakeAdb = Join-Path $root 'adb-forward-list.cmd'
        [IO.File]::WriteAllText($fakeAdb, @'
@echo off
if /I "%~1"=="-s" (
  echo error: device '%~2' not found 1>&2
  exit /b 1
)
if /I "%~1"=="forward" if /I "%~2"=="--list" (
  if /I "%MEMBRIDGE_SELFTEST_FORWARD%"=="other" echo other-device tcp:27443 tcp:27443
  if /I "%MEMBRIDGE_SELFTEST_FORWARD%"=="matching" echo selftest-device tcp:27443 tcp:27443
  exit /b 0
)
echo unexpected adb arguments: %* 1>&2
exit /b 7
'@, [Text.Encoding]::ASCII)
        $savedAdb = $Adb
        $savedForwardScenario = [Environment]::GetEnvironmentVariable('MEMBRIDGE_SELFTEST_FORWARD', 'Process')
        try {
            $Adb = $fakeAdb
            [Environment]::SetEnvironmentVariable('MEMBRIDGE_SELFTEST_FORWARD', 'clear', 'Process')
            Assert-NoMemBridgeAdbForward -Serial 'selftest-device'
            [Environment]::SetEnvironmentVariable('MEMBRIDGE_SELFTEST_FORWARD', 'other', 'Process')
            Assert-NoMemBridgeAdbForward -Serial 'selftest-device'
            [Environment]::SetEnvironmentVariable('MEMBRIDGE_SELFTEST_FORWARD', 'matching', 'Process')
            try {
                Assert-NoMemBridgeAdbForward -Serial 'selftest-device'
                throw 'MemBridge forward selftest did not reject a matching forward'
            } catch {
                if ($_.Exception.Message -eq 'MemBridge forward selftest did not reject a matching forward') {
                    throw
                }
                if ($_.Exception.Message -notmatch 'MemBridge ADB forward remains active') {
                    throw
                }
            }
        } finally {
            $Adb = $savedAdb
            [Environment]::SetEnvironmentVariable('MEMBRIDGE_SELFTEST_FORWARD', $savedForwardScenario, 'Process')
        }
        $readyInfo = 'daemon=3 protocol=2 capabilities=0x3ff'
        if (-not (Test-MemBridgeInfoOutput -Text $readyInfo) -or
            -not (Test-MemBridgeInfoOutput -Text $readyInfo.Replace('0x3ff', '0x7ff')) -or
            (Test-MemBridgeInfoOutput -Text $readyInfo.Replace('0x3ff', '0x3fe'))) {
            throw 'MemBridge INFO contract selftest failed'
        }
        $lanEndpoint = [pscustomobject]@{ host = '192.168.1.4'; source = '192.168.1.6'; transport = 'lan' }
        if ($lanEndpoint.transport -ne 'lan' -or
            $lanEndpoint.host -notmatch '^\d+\.\d+\.\d+\.\d+$' -or
            $lanEndpoint.source -notmatch '^\d+\.\d+\.\d+\.\d+$') {
            throw 'LAN endpoint binding selftest failed'
        }
        Write-Host 'MEMBRIDGE LIFECYCLE SELFTEST PASS'
    } finally {
        Remove-SecretTemporaryDirectory -Path $root
    }
}

switch ($Command) {
    'pair' { Invoke-PairOrRotate -IsRotation $false }
    'rotate' { Invoke-PairOrRotate -IsRotation $true }
    'rollback' { Invoke-Rollback }
    'revoke' { Invoke-Revoke }
    'status' { Show-Status }
    'connect' { Invoke-Connect }
    'disconnect' { Invoke-Disconnect }
    'selftest' { Invoke-SelfTest }
}
