[CmdletBinding()]
param(
    [string]$SourceZip,
    [string]$Controller,
    [string]$InitRc,
    [string]$Service,
    [string]$OutputRoot,
    [string]$Name = ('membridge-hwbp-controller-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$ControllerEntry = 'system/vendor/bin/membridge-productctl'
$InitRcEntry = 'initrc/membridge.rc'
$ServiceEntry = 'service.sh'
if (-not $SourceZip) {
    $SourceZip = Join-Path $PSScriptRoot '..\..\..\build\products\membridge-hwbp-product-20260719-072519\membridge-hwbp-product.zip'
}
if (-not $Controller) {
    $Controller = Join-Path $PSScriptRoot '..\android\ksu-module\system\vendor\bin\membridge-productctl'
}
if ($InitRc -and -not (Test-Path -LiteralPath $InitRc -PathType Leaf)) {
    throw "Init RC is missing: $InitRc"
}
if ($Service -and -not (Test-Path -LiteralPath $Service -PathType Leaf)) {
    throw "Service script is missing: $Service"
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

function Assert-ExpectedPath {
    param([Parameter(Mandatory)][string]$Path, [Parameter(Mandatory)][string]$Kind)

    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "$Kind is missing: $Path"
    }
}

Assert-ExpectedPath -Path $SourceZip -Kind 'Source module ZIP'
Assert-ExpectedPath -Path $Controller -Kind 'Controller'
Add-Type -AssemblyName System.IO.Compression.FileSystem

$TargetEntries = [ordered]@{ $ControllerEntry = $Controller }
if ($InitRc) {
    $TargetEntries[$InitRcEntry] = $InitRc
}
if ($Service) {
    $TargetEntries[$ServiceEntry] = $Service
}

$sourceFull = [IO.Path]::GetFullPath($SourceZip)
$controllerFull = [IO.Path]::GetFullPath($Controller)
$outputParent = [IO.Path]::GetFullPath($OutputRoot)
if ($Name -notmatch '^membridge-hwbp-controller-[0-9]{8}-[0-9]{6}$') {
    throw 'Output name must use membridge-hwbp-controller-YYYYMMDD-HHMMSS'
}
$productRoot = Join-Path $outputParent $Name
if (Test-Path -LiteralPath $productRoot) {
    throw "Refusing to replace existing output: $productRoot"
}
$sourceEntries = Get-ZipEntryMap -Path $sourceFull
foreach ($entryName in $TargetEntries.Keys) {
    if (-not $sourceEntries.ContainsKey($entryName)) {
        throw "Source module ZIP lacks $entryName"
    }
}

$zipPath = Join-Path $productRoot 'membridge-hwbp-product.zip'
New-Item -ItemType Directory -Path $productRoot | Out-Null
try {
    Copy-Item -LiteralPath $sourceFull -Destination $zipPath
    $archive = [IO.Compression.ZipFile]::Open($zipPath, [IO.Compression.ZipArchiveMode]::Update)
    try {
        foreach ($entryName in $TargetEntries.Keys) {
            $entry = $archive.GetEntry($entryName)
            if ($null -eq $entry) {
                throw "Copied module ZIP lacks $entryName"
            }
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
    $replacementHashes = [ordered]@{}
    foreach ($name in $sourceEntries.Keys) {
        $before = $sourceEntries[$name]
        $after = $derivedEntries[$name]
        if ($TargetEntries.Contains($name)) {
            $replacementPath = [IO.Path]::GetFullPath($TargetEntries[$name])
            $replacementHash = (Get-FileHash -LiteralPath $replacementPath -Algorithm SHA256).Hash.ToLowerInvariant()
            $replacementHashes[$name] = $replacementHash
            if ($after.sha256 -ne $replacementHash -or
                $after.length -ne (Get-Item -LiteralPath $replacementPath).Length) {
                throw "Derived module entry does not match the requested replacement: $name"
            }
        } elseif ($before.sha256 -ne $after.sha256 -or $before.length -ne $after.length) {
            throw "Unexpected module payload change: $name"
        }
        if ($before.external_attributes -ne $after.external_attributes -or $before.timestamp -ne $after.timestamp) {
            throw "Derived module metadata changed: $name"
        }
    }
    $manifest = [pscustomobject]@{
        source_zip_sha256 = (Get-FileHash -LiteralPath $sourceFull -Algorithm SHA256).Hash.ToLowerInvariant()
        derived_zip_sha256 = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
        controller_sha256 = $replacementHashes[$ControllerEntry]
        replaced_entries = $replacementHashes
        preserved_entry_count = $sourceEntries.Count - $TargetEntries.Count
    }
    $manifestPath = Join-Path $productRoot 'controller-derivation.json'
    [IO.File]::WriteAllText(
        $manifestPath,
        (($manifest | ConvertTo-Json -Depth 4) + "`n"),
        [Text.UTF8Encoding]::new($false)
    )
    $manifest | ConvertTo-Json -Depth 4
} catch {
    if (Test-Path -LiteralPath $productRoot) {
        Remove-Item -LiteralPath $productRoot -Recurse -Force
    }
    throw
}
