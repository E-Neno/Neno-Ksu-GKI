param(
    [string]$InstalledVendorPasswdPath
)

$ErrorActionPreference = 'Stop'

$systemRoot = $PSScriptRoot
$v2Root = (Resolve-Path (Join-Path $systemRoot '..\..\v2')).Path

function Read-RequiredFile {
    param([string]$Path)

    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "Missing integration file: $Path"
    }
    return [System.IO.File]::ReadAllText($Path)
}

function Assert-ContainsLiteral {
    param(
        [string]$Text,
        [string]$Literal,
        [string]$Description
    )

    if (-not $Text.Contains($Literal)) {
        throw "Missing $Description`: $Literal"
    }
}

$headerPath = Join-Path $v2Root 'membridge_v2_common.h'
$blueprintPath = Join-Path $v2Root 'Android.bp'
$initPath = Join-Path $v2Root 'init.membridge.rc'
$configPath = Join-Path $systemRoot 'config.fs'
$ueventdPath = Join-Path $systemRoot 'ueventd.membridge.rc.fragment'
$policyPath = Join-Path $systemRoot 'sepolicy\vendor\membridge.te'
$contextsPath = Join-Path $systemRoot 'sepolicy\vendor\file_contexts'
$ncmScriptPath = Join-Path $systemRoot '..\membridge-ncm.sh'

$header = Read-RequiredFile $headerPath
$blueprint = Read-RequiredFile $blueprintPath
$init = Read-RequiredFile $initPath
$config = Read-RequiredFile $configPath
$ueventd = Read-RequiredFile $ueventdPath
$policy = Read-RequiredFile $policyPath
$contexts = Read-RequiredFile $contextsPath
$ncmScript = Read-RequiredFile $ncmScriptPath

$requiredHeaderLiterals = @(
    '#define MEMBRIDGE_V2_GATEWAY_PATH "/vendor/bin/membridge_gateway"',
    '#define MEMBRIDGE_V2_INIT_SOCKET_NAME "membridge_v2"',
    '#define MEMBRIDGE_V2_INIT_SOCKET_PATH "/dev/socket/membridge_v2"',
    '#define MEMBRIDGE_V2_GATEWAY_UID 2918U',
    '#define MEMBRIDGE_V2_PROXY_UID   2919U',
    '"u:r:vendor_membridge_worker:s0"',
    '"u:r:vendor_membridge_gateway:s0"'
)
foreach ($literal in $requiredHeaderLiterals) {
    Assert-ContainsLiteral $header $literal 'fixed production contract'
}
if ($header -notmatch '(?s)#define MEMBRIDGE_V2_TOKEN_PATH\s+\\\s*"/data/vendor/membridge/membridge\.token"') {
    throw 'Fixed production token path is missing or changed'
}

$requiredConfigLiterals = @(
    "[AID_VENDOR_MEMBRIDGE_GATEWAY]`nvalue: 2918",
    "[AID_VENDOR_MEMBRIDGE_PROXY]`nvalue: 2919",
    '[/vendor/bin/membridge_worker]',
    '[/vendor/bin/membridge_gateway]'
)
foreach ($literal in $requiredConfigLiterals) {
    Assert-ContainsLiteral $config $literal 'config.fs entry'
}

$requiredInitLiterals = @(
    'service vendor.membridge_worker /vendor/bin/membridge_worker',
    'capabilities KILL SETGID SETUID SETPCAP SYS_PTRACE',
    'socket membridge_v2 stream 0600 vendor_membridge_proxy vendor_membridge_proxy u:object_r:vendor_membridge_socket:s0',
    'mkdir /data/vendor/membridge 0700 root root',
    'disabled',
    'oneshot'
)
foreach ($literal in $requiredInitLiterals) {
    Assert-ContainsLiteral $init $literal 'init contract'
}

foreach ($module in @('membridge_worker', 'membridge_gateway')) {
    Assert-ContainsLiteral $blueprint "name: `"$module`"" 'Soong module'
}
Assert-ContainsLiteral $blueprint 'vendor: true' 'vendor partition build'
Assert-ContainsLiteral $ueventd '/dev/mem_rw 0600 root root' 'ueventd device rule'

$requiredContextLiterals = @(
    '/vendor/bin/membridge_worker',
    'vendor_membridge_worker_exec',
    '/vendor/bin/membridge_gateway',
    'vendor_membridge_gateway_exec',
    '/data/vendor/membridge/membridge\.token',
    'vendor_membridge_token_file',
    '/dev/socket/membridge_v2',
    'vendor_membridge_socket',
    '/dev/mem_rw',
    'vendor_membridge_device'
)
foreach ($literal in $requiredContextLiterals) {
    Assert-ContainsLiteral $contexts $literal 'file context'
}

$requiredPolicyLiterals = @(
    'init_daemon_domain(vendor_membridge_worker)',
    'domain_auto_trans(vendor_membridge_worker, vendor_membridge_gateway_exec,',
    'allowxperm vendor_membridge_worker vendor_membridge_device:chr_file ioctl {',
    '0x4d03',
    '0x4d04',
    '0x4d05',
    '0x4d06'
)
foreach ($literal in $requiredPolicyLiterals) {
    Assert-ContainsLiteral $policy $literal 'SELinux policy boundary'
}
$ioctlMatch = [regex]::Match(
    $policy,
    '(?s)allowxperm vendor_membridge_worker vendor_membridge_device:chr_file ioctl \{(?<body>.*?)\};'
)
if (-not $ioctlMatch.Success) {
    throw 'Unable to isolate the MemBridge ioctl allowxperm block'
}
$ioctlBody = $ioctlMatch.Groups['body'].Value
if ($ioctlBody.Contains('0x4d01') -or $ioctlBody.Contains('0x4d02')) {
    throw 'SELinux ioctl allowlist includes a forbidden legacy read/write ioctl'
}

$ncmUpStart = $ncmScript.IndexOf("up() {")
$ncmGuardLiteral = 'die "up is disabled until v2 worker/gateway, TLS proxy domain, and a tested session-gate kernel are integrated"'
$ncmGuard = $ncmScript.IndexOf($ncmGuardLiteral, $ncmUpStart)
$ncmValidation = $ncmScript.IndexOf('    validate_config', $ncmUpStart)
if ($ncmUpStart -lt 0 -or $ncmGuard -lt $ncmUpStart -or
    $ncmValidation -lt 0 -or $ncmGuard -gt $ncmValidation) {
    throw 'Manual NCM up must fail closed before validation or any state change'
}

$textFiles = @(
    $headerPath,
    $blueprintPath,
    $initPath,
    $configPath,
    $ueventdPath,
    $policyPath,
    $contextsPath,
    $ncmScriptPath,
    $PSCommandPath
)
foreach ($path in $textFiles) {
    $bytes = [System.IO.File]::ReadAllBytes($path)
    if ($bytes.Length -gt 0 -and $bytes[-1] -ne 10) {
        throw "Missing final LF: $path"
    }
    for ($index = 0; $index -lt $bytes.Length - 1; $index++) {
        if ($bytes[$index] -eq 13 -and $bytes[$index + 1] -eq 10) {
            throw "CRLF is not allowed: $path"
        }
    }
    $lineNumber = 0
    foreach ($line in [System.IO.File]::ReadAllLines($path)) {
        $lineNumber++
        if ($line -match '[ \t]+$') {
            throw "Trailing whitespace: $path`:$lineNumber"
        }
    }
}

if ($InstalledVendorPasswdPath) {
    $expected = @{
        'vendor_membridge_gateway' = 2918
        'vendor_membridge_proxy' = 2919
    }
    foreach ($line in [System.IO.File]::ReadAllLines(
            (Resolve-Path $InstalledVendorPasswdPath).Path)) {
        if (-not $line -or $line.StartsWith('#')) {
            continue
        }
        $fields = $line.Split(':')
        if ($fields.Count -lt 4) {
            throw "Malformed passwd line: $line"
        }
        $name = $fields[0]
        $uid = 0
        if (-not [int]::TryParse($fields[2], [ref]$uid)) {
            throw "Malformed passwd UID: $line"
        }
        foreach ($entry in $expected.GetEnumerator()) {
            if (($name -eq $entry.Key -and $uid -ne $entry.Value) -or
                ($uid -eq $entry.Value -and $name -ne $entry.Key)) {
                throw "AID collision for $($entry.Key)/$($entry.Value): $line"
            }
        }
    }
}

Write-Output 'MemBridge Android system integration static validation passed.'
