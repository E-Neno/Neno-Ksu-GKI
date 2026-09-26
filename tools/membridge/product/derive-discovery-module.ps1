[CmdletBinding()]
param(
    [string]$SourceZip,
    [string]$Worker,
    [string]$Gateway,
    [string]$Controller,
    [string]$OutputRoot,
    [string]$Name = ('membridge-hwbp-discovery-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$TargetEntries = @{
    'system/vendor/bin/membridge_worker' = $Worker
    'system/vendor/bin/membridge_gateway' = $Gateway
}

if (-not $SourceZip) {
    $SourceZip = Join-Path $PSScriptRoot '..\..\..\build\products\membridge-hwbp-controller-20260720-040001\membridge-hwbp-product.zip'
}
if (-not $Worker) {
    $TargetEntries['system/vendor/bin/membridge_worker'] = Join-Path $PSScriptRoot '..\..\..\build\tools\membridge-v2\membridge_worker'
}
if (-not $Gateway) {
    $TargetEntries['system/vendor/bin/membridge_gateway'] = Join-Path $PSScriptRoot '..\..\..\build\tools\membridge-v2\membridge_gateway'
}
if (-not $Controller) {
    $Controller = Join-Path $PSScriptRoot '..\android\ksu-module\system\vendor\bin\membridge-productctl'
}
if (-not $OutputRoot) {
    $OutputRoot = Join-Path $PSScriptRoot '..\..\..\build\products'
}

function Get-Sha256Hex {
    param([Parameter(Mandatory)][IO.Stream]$Stream)

    $hash = [Security.Cryptography.SHA256]::Create()
    try {
        return ([BitConverter]::ToString($hash.ComputeHash($Stream))).Replace('-', '').ToLowerInvariant()
    } finally {
        $hash.Dispose()
    }
}

function Get-ZipEntryMap {
    param([Parameter(Mandatory)][string]$Path)

    $archive = [IO.Compression.ZipFile]::OpenRead($Path)
    try {
        $entries = @{}
        foreach ($entry in $archive.Entries) {
            if ($entries.ContainsKey($entry.FullName)) {
                throw "Duplicate ZIP entry: $($entry.FullName)"
            }
            $stream = $entry.Open()
            try {
                $entries[$entry.FullName] = [pscustomobject]@{
                    length = [long]$entry.Length
                    sha256 = Get-Sha256Hex -Stream $stream
                    external_attributes = [int]$entry.ExternalAttributes
                    timestamp = $entry.LastWriteTime
                }
            } finally {
                $stream.Dispose()
            }
        }
        return $entries
    } finally {
        $archive.Dispose()
    }
}

function Assert-File {
    param([Parameter(Mandatory)][string]$Path, [Parameter(Mandatory)][string]$Kind)

    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "$Kind is missing: $Path"
    }
}

function Assert-ProductGatewayWorker {
    param([Parameter(Mandatory)][string]$Path)

    $text = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($Path))
    if (-not $text.Contains('/data/vendor/membridge/bin/membridge_gateway')) {
        throw "Worker is not compiled for the product gateway path: $Path"
    }
}

Add-Type -AssemblyName System.IO.Compression.FileSystem
Assert-File -Path $SourceZip -Kind 'Source module ZIP'
Assert-File -Path $Controller -Kind 'Controller'
foreach ($path in $TargetEntries.Values) {
    Assert-File -Path $path -Kind 'Discovery runtime binary'
}
Assert-ProductGatewayWorker -Path $TargetEntries['system/vendor/bin/membridge_worker']

$sourceFull = [IO.Path]::GetFullPath($SourceZip)
$controllerFull = [IO.Path]::GetFullPath($Controller)
$outputParent = [IO.Path]::GetFullPath($OutputRoot)
if ($Name -notmatch '^membridge-hwbp-discovery-[0-9]{8}-[0-9]{6}$') {
    throw 'Output name must use membridge-hwbp-discovery-YYYYMMDD-HHMMSS'
}
$productRoot = Join-Path $outputParent $Name
if (Test-Path -LiteralPath $productRoot) {
    throw "Refusing to replace existing output: $productRoot"
}

$sourceEntries = Get-ZipEntryMap -Path $sourceFull
foreach ($entry in (@($TargetEntries.Keys) + 'system/vendor/bin/membridge-productctl')) {
    if (-not $sourceEntries.ContainsKey($entry)) {
        throw "Source module ZIP lacks $entry"
    }
}
$controllerHash = (Get-FileHash -LiteralPath $controllerFull -Algorithm SHA256).Hash.ToLowerInvariant()
if ($sourceEntries['system/vendor/bin/membridge-productctl'].sha256 -ne $controllerHash) {
    throw 'Source module controller does not match the audited controller'
}

$zipPath = Join-Path $productRoot 'membridge-hwbp-product.zip'
New-Item -ItemType Directory -Path $productRoot | Out-Null
Copy-Item -LiteralPath $sourceFull -Destination $zipPath
$archive = [IO.Compression.ZipFile]::Open($zipPath, [IO.Compression.ZipArchiveMode]::Update)
try {
    foreach ($entryName in $TargetEntries.Keys) {
        $entry = $archive.GetEntry($entryName)
        $attributes = $entry.ExternalAttributes
        $timestamp = $entry.LastWriteTime
        $entry.Delete()
        $replacement = $archive.CreateEntry($entryName, [IO.Compression.CompressionLevel]::Optimal)
        $replacement.ExternalAttributes = $attributes
        $replacement.LastWriteTime = $timestamp
        $input = [IO.File]::OpenRead([IO.Path]::GetFullPath($TargetEntries[$entryName]))
        $output = $replacement.Open()
        try {
            $input.CopyTo($output)
        } finally {
            $output.Dispose()
            $input.Dispose()
        }
    }
} finally {
    $archive.Dispose()
}

$derivedEntries = Get-ZipEntryMap -Path $zipPath
if ($sourceEntries.Count -ne $derivedEntries.Count -or
    (@($sourceEntries.Keys | Sort-Object) -join "`n") -ne (@($derivedEntries.Keys | Sort-Object) -join "`n")) {
    throw 'Derived module ZIP entry set changed'
}

$runtimeHashes = @{}
foreach ($entryName in $TargetEntries.Keys) {
    $sourcePath = [IO.Path]::GetFullPath($TargetEntries[$entryName])
    $expectedHash = (Get-FileHash -LiteralPath $sourcePath -Algorithm SHA256).Hash.ToLowerInvariant()
    $runtimeHashes[$entryName] = $expectedHash
    $after = $derivedEntries[$entryName]
    if ($after.sha256 -ne $expectedHash -or $after.length -ne (Get-Item -LiteralPath $sourcePath).Length) {
        throw "Derived entry does not match requested runtime: $entryName"
    }
}
foreach ($entryName in $sourceEntries.Keys) {
    if ($TargetEntries.ContainsKey($entryName)) {
        continue
    }
    $before = $sourceEntries[$entryName]
    $after = $derivedEntries[$entryName]
    if ($before.sha256 -ne $after.sha256 -or $before.length -ne $after.length) {
        throw "Unexpected module payload change: $entryName"
    }
}

$manifest = [ordered]@{
    source_zip_sha256 = (Get-FileHash -LiteralPath $sourceFull -Algorithm SHA256).Hash.ToLowerInvariant()
    derived_zip_sha256 = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
    controller_sha256 = $controllerHash
    replaced_entries = $runtimeHashes
    preserved_entry_count = $sourceEntries.Count - $TargetEntries.Count
}
$manifestPath = Join-Path $productRoot 'discovery-derivation.json'
[IO.File]::WriteAllText(
    $manifestPath,
    (($manifest | ConvertTo-Json -Depth 4) + "`n"),
    [Text.UTF8Encoding]::new($false)
)
$manifest | ConvertTo-Json -Depth 4
