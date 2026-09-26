param(
    [string]$ModuleRoot = (Join-Path $PSScriptRoot '..\android\ksu-module'),
    [string]$DiscoveryScript = (Join-Path $PSScriptRoot 'softap-discovery.ps1')
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if (-not (Test-Path -LiteralPath $ModuleRoot -PathType Container)) {
    throw "Active module root is missing: $ModuleRoot"
}

$activeFiles = @(
    'initrc\membridge.rc',
    'service.sh',
    'post-fs-data.sh',
    'uninstall.sh',
    'sepolicy.rule',
    'system\vendor\bin\membridge-productctl'
)
foreach ($relative in $activeFiles) {
    $path = Join-Path $ModuleRoot $relative
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Active module file is missing: $path"
    }
    $text = [IO.File]::ReadAllText($path)
    if ($text -match '(?i)uhid|ncm') {
        throw "Retired UHID/NCM token remains in active module file: $path"
    }
}

$initrc = [IO.File]::ReadAllText((Join-Path $ModuleRoot 'initrc\membridge.rc'))
$productctl = [IO.File]::ReadAllText((Join-Path $ModuleRoot 'system\vendor\bin\membridge-productctl'))
if ($initrc -notmatch 'socket membridge_v2 stream 0600 2919 2919') {
    throw 'membridge_v2 init socket contract is missing'
}
if ($initrc -notmatch 'service vendor\.membridge_lan_watchdog') {
    throw 'LAN watchdog service is missing'
}
if ($productctl -notmatch 'lan-apply-config|lan-watchdog') {
    throw 'LAN productctl dispatch is missing'
}

if (-not (Test-Path -LiteralPath $DiscoveryScript -PathType Leaf)) {
    throw "SoftAP discovery script is missing: $DiscoveryScript"
}
& pwsh.exe -NoLogo -NoProfile -NonInteractive -File $DiscoveryScript -Command selftest
if ($LASTEXITCODE -ne 0) {
    throw "SoftAP discovery selftest failed with exit code $LASTEXITCODE"
}

Write-Output 'ACTIVE SOFTAP+LAN LIFECYCLE CONTRACT PASS'
