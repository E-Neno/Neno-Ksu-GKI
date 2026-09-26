[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$SourceZip,
    [Parameter(Mandatory)][string]$Worker,
    [Parameter(Mandatory)][string]$Gateway,
    [string]$TlsProxy,
    [string]$HwbpClient,
    [string]$UhidDaemon,
    [string]$Policy,
    [string]$OutputRoot = 'D:\Neno-Ksu-GKI\build\products',
    [string]$Name = ('membridge-hwbp-daemon-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
Add-Type -AssemblyName System.IO.Compression.FileSystem

$replacements = [ordered]@{
    'system/vendor/bin/membridge_worker' = $Worker
    'system/vendor/bin/membridge_gateway' = $Gateway
}
if ($TlsProxy) {
    $replacements['system/vendor/bin/membridge_tls_proxy'] = $TlsProxy
}
if ($HwbpClient) {
    $replacements['system/vendor/bin/hwbp_client'] = $HwbpClient
}
if ($UhidDaemon) {
    $replacements['system/vendor/bin/uhid_daemon'] = $UhidDaemon
}
if ($Policy) {
    $replacements['sepolicy.rule'] = $Policy
}
foreach ($path in @($SourceZip, $Worker, $Gateway, $TlsProxy, $HwbpClient, $UhidDaemon, $Policy)) {
    if (-not $path) { continue }
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Required file is missing: $path"
    }
}
if ($Name -notmatch '^membridge-hwbp-daemon-[0-9]{8}-[0-9]{6}$') {
    throw 'Output name must use membridge-hwbp-daemon-YYYYMMDD-HHMMSS'
}
$sourceFull = [IO.Path]::GetFullPath($SourceZip)
$outputParent = [IO.Path]::GetFullPath($OutputRoot)
$productRoot = Join-Path $outputParent $Name
$zipPath = Join-Path $productRoot 'membridge-hwbp-product.zip'
if (Test-Path -LiteralPath $productRoot) {
    throw "Refusing to replace existing output: $productRoot"
}
New-Item -ItemType Directory -Path $productRoot | Out-Null

function Get-EntryMap([string]$Path) {
    $archive = [IO.Compression.ZipFile]::OpenRead($Path)
    try {
        $map = @{}
        foreach ($entry in $archive.Entries) {
            $stream = $entry.Open()
            try {
                $sha = [Security.Cryptography.SHA256]::Create()
                try { $hash = ([BitConverter]::ToString($sha.ComputeHash($stream))).Replace('-', '').ToLowerInvariant() }
                finally { $sha.Dispose() }
            } finally { $stream.Dispose() }
            $map[$entry.FullName] = [pscustomobject]@{
                sha256 = $hash
                length = [long]$entry.Length
                attributes = [int]$entry.ExternalAttributes
                timestamp = $entry.LastWriteTime
            }
        }
        return $map
    } finally { $archive.Dispose() }
}

$before = Get-EntryMap $sourceFull
foreach ($entryName in $replacements.Keys) {
    if (-not $before.ContainsKey($entryName)) {
        throw "Source ZIP lacks required entry: $entryName"
    }
}
Copy-Item -LiteralPath $sourceFull -Destination $zipPath
$archive = [IO.Compression.ZipFile]::Open($zipPath, [IO.Compression.ZipArchiveMode]::Update)
try {
    foreach ($entryName in $replacements.Keys) {
        $old = $archive.GetEntry($entryName)
        $attributes = $old.ExternalAttributes
        $timestamp = $old.LastWriteTime
        $old.Delete()
        $replacement = $archive.CreateEntry($entryName, [IO.Compression.CompressionLevel]::Optimal)
        $replacement.ExternalAttributes = $attributes
        $replacement.LastWriteTime = $timestamp
        $input = [IO.File]::OpenRead([IO.Path]::GetFullPath($replacements[$entryName]))
        $output = $replacement.Open()
        try { $input.CopyTo($output) }
        finally { $output.Dispose(); $input.Dispose() }
    }
} finally { $archive.Dispose() }

$after = Get-EntryMap $zipPath
if ($before.Count -ne $after.Count -or
    (@($before.Keys | Sort-Object) -join "`n") -ne (@($after.Keys | Sort-Object) -join "`n")) {
    throw 'Derived ZIP entry set changed'
}
foreach ($entryName in $before.Keys) {
    if ($replacements.Contains($entryName)) { continue }
    $b = $before[$entryName]; $a = $after[$entryName]
    if ($b.sha256 -ne $a.sha256 -or $b.length -ne $a.length -or
        $b.attributes -ne $a.attributes -or $b.timestamp -ne $a.timestamp) {
        throw "Unexpected non-daemon entry change: $entryName"
    }
}
$manifest = [ordered]@{
    source_zip_sha256 = (Get-FileHash -LiteralPath $sourceFull -Algorithm SHA256).Hash.ToLowerInvariant()
    derived_zip_sha256 = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
    worker_sha256 = (Get-FileHash -LiteralPath $Worker -Algorithm SHA256).Hash.ToLowerInvariant()
    gateway_sha256 = (Get-FileHash -LiteralPath $Gateway -Algorithm SHA256).Hash.ToLowerInvariant()
    tls_proxy_sha256 = if ($TlsProxy) { (Get-FileHash -LiteralPath $TlsProxy -Algorithm SHA256).Hash.ToLowerInvariant() } else { $null }
    hwbp_client_sha256 = if ($HwbpClient) { (Get-FileHash -LiteralPath $HwbpClient -Algorithm SHA256).Hash.ToLowerInvariant() } else { $null }
    uhid_daemon_sha256 = if ($UhidDaemon) { (Get-FileHash -LiteralPath $UhidDaemon -Algorithm SHA256).Hash.ToLowerInvariant() } else { $null }
    policy_sha256 = if ($Policy) { (Get-FileHash -LiteralPath $Policy -Algorithm SHA256).Hash.ToLowerInvariant() } else { $null }
    replaced_entries = @($replacements.Keys)
    preserved_entry_count = $before.Count - $replacements.Count
}
$manifestJson = $manifest | ConvertTo-Json -Depth 4
[IO.File]::WriteAllText(
    (Join-Path $productRoot 'daemon-derivation.json'),
    $manifestJson,
    [Text.UTF8Encoding]::new($false)
)
Write-Host "PRODUCT_ROOT=$productRoot"
Write-Host "MODULE_ZIP=$zipPath"
