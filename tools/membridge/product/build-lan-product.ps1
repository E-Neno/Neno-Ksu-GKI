[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Worker,
    [Parameter(Mandatory)][string]$Gateway,
    [Parameter(Mandatory)][string]$Proxy,
    [Parameter(Mandatory)][string]$Hwbp,
    [Parameter(Mandatory)][string]$PairingDevice,
    [string]$OutputRoot = 'D:\Neno-Ksu-GKI\build\products',
    [string]$ProductName = 'membridge-lan-product'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$template = Join-Path $repoRoot 'tools\membridge\android\ksu-module'
$productRoot = Join-Path $OutputRoot ("{0}-{1}" -f $ProductName, (Get-Date -Format 'yyyyMMdd-HHmmss'))
$staging = Join-Path $productRoot 'module'
$zip = Join-Path $productRoot "$ProductName.zip"

function Require-File([string]$Path, [string]$Name) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { throw "$Name is missing: $Path" }
    (Resolve-Path -LiteralPath $Path).Path
}

function Require-Directory([string]$Path, [string]$Name) {
    if (-not (Test-Path -LiteralPath $Path -PathType Container)) { throw "$Name is missing: $Path" }
    (Resolve-Path -LiteralPath $Path).Path
}

function New-NormalizedModuleZip([string]$SourceDirectory, [string]$DestinationPath) {
    $sourceRoot = [IO.Path]::GetFullPath($SourceDirectory).TrimEnd('\')
    $archive = [IO.Compression.ZipFile]::Open($DestinationPath, [IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($file in Get-ChildItem -LiteralPath $sourceRoot -File -Recurse | Sort-Object FullName) {
            $relative = $file.FullName.Substring($sourceRoot.Length + 1).Replace('\', '/')
            $entry = $archive.CreateEntry($relative, [IO.Compression.CompressionLevel]::Optimal)
            $entry.LastWriteTime = $file.LastWriteTime
            $input = $file.OpenRead(); $output = $entry.Open()
            try { $input.CopyTo($output) } finally { $output.Dispose(); $input.Dispose() }
        }
    } finally { $archive.Dispose() }
}

$worker = Require-File $Worker 'MemBridge worker'
$gateway = Require-File $Gateway 'MemBridge gateway'
$proxy = Require-File $Proxy 'MemBridge TLS proxy'
$hwbp = Require-File $Hwbp 'HWBP client'
$pairing = Require-Directory $PairingDevice 'device pairing directory'

foreach ($name in @('membridge.token','ca-cert.pem','server-cert.pem','server-key.pem','client-allowlist.txt')) {
    Require-File (Join-Path $pairing $name) "pairing file $name" | Out-Null
}

if (Test-Path -LiteralPath $productRoot) { throw "Refusing to replace product output: $productRoot" }
New-Item -ItemType Directory -Force -Path $staging | Out-Null
try {
    Get-ChildItem -LiteralPath $template -Force | Copy-Item -Destination $staging -Recurse -Force
    Get-ChildItem -LiteralPath $staging -Recurse -File | Where-Object { $_.Name -match '\.pre-|\.work$|\.bak$' } | Remove-Item -Force

    $activeFiles = Get-ChildItem -LiteralPath $staging -Recurse -File
    foreach ($file in $activeFiles) {
        $text = Get-Content -LiteralPath $file.FullName -Raw
        if ($text -match '(?i)uhid|ncm') { throw "Retired UHID/NCM token remains in active module file: $($file.FullName)" }
    }

    $vendorBin = Join-Path $staging 'system\vendor\bin'
    $device = Join-Path $staging 'device'
    New-Item -ItemType Directory -Force -Path $vendorBin, $device | Out-Null
    Copy-Item -LiteralPath $worker -Destination (Join-Path $vendorBin 'membridge_worker')
    Copy-Item -LiteralPath $gateway -Destination (Join-Path $vendorBin 'membridge_gateway')
    Copy-Item -LiteralPath $proxy -Destination (Join-Path $vendorBin 'membridge_tls_proxy')
    Copy-Item -LiteralPath $hwbp -Destination (Join-Path $vendorBin 'hwbp_client')
    foreach ($name in @('membridge.token','ca-cert.pem','server-cert.pem','server-key.pem','client-allowlist.txt')) {
        Copy-Item -LiteralPath (Join-Path $pairing $name) -Destination $device
    }

    $ctl = Get-Content -LiteralPath (Join-Path $staging 'system\vendor\bin\membridge-productctl') -Raw
    foreach ($required in @('lan-up)', 'lan-apply-config)', 'lan-watchdog)', 'publish_overlay_transport', 'transport=lan')) {
        if (-not $ctl.Contains($required)) { throw "LAN contract missing from productctl: $required" }
    }
    $serviceText = Get-Content -LiteralPath (Join-Path $staging 'service.sh') -Raw
    foreach ($required in @('install_exec_atomic', 'require_productctl_ready', 'vendor_membridge_tool_exec')) {
        if (-not $serviceText.Contains($required)) { throw "Executable integrity guard missing from service.sh: $required" }
    }
    $rc = Get-Content -LiteralPath (Join-Path $staging 'initrc\membridge.rc') -Raw
    foreach ($required in @('vendor.membridge_lan_setup','vendor.membridge_lan_teardown','vendor.membridge_lan_watchdog')) {
        if (-not $rc.Contains("service $required ")) { throw "LAN init service missing: $required" }
    }

    New-NormalizedModuleZip $staging $zip
    $manifest = foreach ($file in Get-ChildItem -LiteralPath $productRoot -File -Recurse | Sort-Object FullName) {
        $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        "$hash  $($file.FullName.Substring($productRoot.Length + 1).Replace('\','/'))"
    }
    [IO.File]::WriteAllText((Join-Path $productRoot 'SHA256SUMS.txt'), (($manifest -join "`n") + "`n"), [Text.UTF8Encoding]::new($false))
    Write-Host "PRODUCT_ROOT=$productRoot"
    Write-Host "MODULE_ZIP=$zip"
} catch {
    if (Test-Path -LiteralPath $productRoot) { Remove-Item -LiteralPath $productRoot -Recurse -Force }
    throw
}
