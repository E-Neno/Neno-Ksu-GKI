[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [string]$SourceZip,
    [Parameter(Mandatory)]
    [string]$PolicyFile,
    [string]$OutputRoot,
    [string]$Name = ('membridge-hwbp-policy-' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$TargetEntry = 'sepolicy.rule'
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

Add-Type -AssemblyName System.IO.Compression.FileSystem
Assert-File -Path $SourceZip -Kind 'Source module ZIP'
Assert-File -Path $PolicyFile -Kind 'Policy file'

$sourceFull = [IO.Path]::GetFullPath($SourceZip)
$policyFull = [IO.Path]::GetFullPath($PolicyFile)
$outputParent = [IO.Path]::GetFullPath($OutputRoot)
if ($Name -notmatch '^membridge-hwbp-policy-[0-9]{8}-[0-9]{6}$') {
    throw 'Output name must use membridge-hwbp-policy-YYYYMMDD-HHMMSS'
}
$productRoot = Join-Path $outputParent $Name
if (Test-Path -LiteralPath $productRoot) {
    throw "Refusing to replace existing output: $productRoot"
}

$sourceEntries = Get-ZipEntryMap -Path $sourceFull
if (-not $sourceEntries.ContainsKey($TargetEntry)) {
    throw "Source module ZIP lacks $TargetEntry"
}

$zipPath = Join-Path $productRoot 'membridge-hwbp-product.zip'
$temporaryZipPath = "$zipPath.tmp"
New-Item -ItemType Directory -Path $productRoot | Out-Null
try {
    Copy-Item -LiteralPath $sourceFull -Destination $temporaryZipPath
    $archive = [IO.Compression.ZipFile]::Open($temporaryZipPath, [IO.Compression.ZipArchiveMode]::Update)
    try {
        $entry = $archive.GetEntry($TargetEntry)
        if ($null -eq $entry) {
            throw "Copied module ZIP lacks $TargetEntry"
        }
        $attributes = $entry.ExternalAttributes
        $timestamp = $entry.LastWriteTime
        $entry.Delete()
        $replacement = $archive.CreateEntry($TargetEntry, [IO.Compression.CompressionLevel]::Optimal)
        $replacement.ExternalAttributes = $attributes
        $replacement.LastWriteTime = $timestamp
        $input = [IO.File]::OpenRead($policyFull)
        $output = $replacement.Open()
        try {
            $input.CopyTo($output)
        } finally {
            $output.Dispose()
            $input.Dispose()
        }
    } finally {
        $archive.Dispose()
    }

    $derivedEntries = Get-ZipEntryMap -Path $temporaryZipPath
    if ($sourceEntries.Count -ne $derivedEntries.Count -or
        (@($sourceEntries.Keys | Sort-Object) -join "`n") -ne (@($derivedEntries.Keys | Sort-Object) -join "`n")) {
        throw 'Derived module ZIP entry set changed'
    }

    $policyHash = (Get-FileHash -LiteralPath $policyFull -Algorithm SHA256).Hash.ToLowerInvariant()
    foreach ($entryName in $sourceEntries.Keys) {
        $before = $sourceEntries[$entryName]
        $after = $derivedEntries[$entryName]
        if ($entryName -eq $TargetEntry) {
            if ($after.sha256 -ne $policyHash -or $after.length -ne (Get-Item -LiteralPath $policyFull).Length) {
                throw 'Derived policy entry does not match the requested policy file'
            }
        } elseif ($before.sha256 -ne $after.sha256 -or $before.length -ne $after.length) {
            throw "Unexpected module payload change: $entryName"
        }
        if ($before.external_attributes -ne $after.external_attributes -or $before.timestamp -ne $after.timestamp) {
            throw "Derived module metadata changed: $entryName"
        }
    }

    Move-Item -LiteralPath $temporaryZipPath -Destination $zipPath
    $manifest = [ordered]@{
        source_zip_sha256 = (Get-FileHash -LiteralPath $sourceFull -Algorithm SHA256).Hash.ToLowerInvariant()
        derived_zip_sha256 = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
        policy_sha256 = $policyHash
        replaced_entry = $TargetEntry
        preserved_entry_count = $sourceEntries.Count - 1
    }
    $manifestPath = Join-Path $productRoot 'policy-derivation.json'
    [IO.File]::WriteAllText(
        $manifestPath,
        (($manifest | ConvertTo-Json -Depth 4) + "`n"),
        [Text.UTF8Encoding]::new($false)
    )
    $manifest | ConvertTo-Json -Depth 4
} catch {
    if (Test-Path -LiteralPath $temporaryZipPath -PathType Leaf) {
        Remove-Item -LiteralPath $temporaryZipPath -Force
    }
    throw
}
