param(
    [string]$NdkRoot = 'C:\Users\hxie7\android-ndk\android-ndk-r27b',
    [string]$OutputDirectory = 'D:\Neno-Ksu-GKI\build\tools\membridge-v2',
    [switch]$BuildTests
)

$ErrorActionPreference = 'Stop'

$clang = Join-Path $NdkRoot 'toolchains\llvm\prebuilt\windows-x86_64\bin\aarch64-linux-android35-clang.cmd'
$readelf = Join-Path $NdkRoot 'toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-readelf.exe'
$common = Join-Path $PSScriptRoot 'membridge_v2_common.c'
$worker = Join-Path $PSScriptRoot 'membridge_worker.c'
$gateway = Join-Path $PSScriptRoot 'membridge_gateway.c'
$unitTests = Join-Path $PSScriptRoot 'membridge_v2_tests.c'
$processTests = Join-Path $PSScriptRoot 'membridge_v2_process_tests.c'

if (-not (Test-Path -LiteralPath $clang)) {
    throw "NDK compiler not found: $clang"
}
if (-not (Test-Path -LiteralPath $readelf)) {
    throw "NDK ELF inspector not found: $readelf"
}

New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null

$knownOutputNames = @(
    'membridge_worker',
    'membridge_gateway',
    'membridge_worker_test',
    'membridge_gateway_test',
    'membridge_v2_tests',
    'membridge_v2_process_tests',
    'SHA256SUMS.txt'
)
foreach ($name in $knownOutputNames) {
    $path = Join-Path $OutputDirectory $name
    if (Test-Path -LiteralPath $path) {
        if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
            throw "Refusing to replace non-file build output: $path"
        }
        Remove-Item -LiteralPath $path -Force
    }
}

$commonFlags = @(
    '-std=gnu11',
    '-O2',
    '-fPIE',
    '-pie',
    '-Wl,-z,max-page-size=16384',
    '-Wl,-z,noexecstack',
    '-fstack-protector-strong',
    '-D_FORTIFY_SOURCE=2',
    '-Wall',
    '-Wextra',
    '-Werror'
)

function Assert-MemBridgeElf {
    param([string]$Path)

    $inspection = & $readelf -h -l -d $Path 2>&1
    if ($LASTEXITCODE -ne 0) {
        throw "ELF inspection failed for $Path with exit code $LASTEXITCODE"
    }
    $text = [string]::Join("`n", [string[]]$inspection)
    if ($text -notmatch '(?m)^\s*Type:\s+DYN\b') {
        throw "Expected a PIE ET_DYN executable: $Path"
    }
    if ($text -notmatch '\[Requesting program interpreter: /system/bin/linker64\]') {
        throw "Missing Android dynamic linker; refusing unsupported static PIE: $Path"
    }
    if ($text -notmatch '\(NEEDED\)\s+Shared library: \[libc\.so\]') {
        throw "Missing Android libc dependency: $Path"
    }
    if ($text -notmatch '\(FLAGS\)\s+BIND_NOW' -or
        $text -notmatch '\(FLAGS_1\)\s+NOW PIE') {
        throw "Missing BIND_NOW or PIE dynamic flags: $Path"
    }

    $loadLines = @($inspection | Where-Object { $_ -match '^\s*LOAD\s' })
    if (-not $loadLines) {
        throw "No ELF LOAD segments found: $Path"
    }
    foreach ($line in $loadLines) {
        if ($line -notmatch '0x([0-9a-fA-F]+)\s*$' -or
            [Convert]::ToUInt64($Matches[1], 16) -lt 0x4000) {
            throw "ELF LOAD segment is not 16 KiB aligned: $Path"
        }
    }
}

function Invoke-MemBridgeCompile {
    param(
        [string]$Output,
        [string[]]$Sources,
        [string[]]$ExtraFlags = @()
    )

    & $clang @commonFlags @ExtraFlags -o $Output @Sources
    if ($LASTEXITCODE -ne 0) {
        throw "NDK compilation failed for $Output with exit code $LASTEXITCODE"
    }
    Assert-MemBridgeElf -Path $Output
}

$workerOutput = Join-Path $OutputDirectory 'membridge_worker'
$gatewayOutput = Join-Path $OutputDirectory 'membridge_gateway'
Invoke-MemBridgeCompile -Output $workerOutput -Sources @($common, $worker)
Invoke-MemBridgeCompile -Output $gatewayOutput -Sources @($common, $gateway)

$outputs = @($workerOutput, $gatewayOutput)
if ($BuildTests) {
    $testFlags = @('-DMEMBRIDGE_V2_TESTING=1')
    $workerTestOutput = Join-Path $OutputDirectory 'membridge_worker_test'
    $gatewayTestOutput = Join-Path $OutputDirectory 'membridge_gateway_test'
    $unitTestOutput = Join-Path $OutputDirectory 'membridge_v2_tests'
    $processTestOutput = Join-Path $OutputDirectory 'membridge_v2_process_tests'

    Invoke-MemBridgeCompile -Output $workerTestOutput -Sources @($common, $worker) -ExtraFlags $testFlags
    Invoke-MemBridgeCompile -Output $gatewayTestOutput -Sources @($common, $gateway) -ExtraFlags $testFlags
    Invoke-MemBridgeCompile -Output $unitTestOutput -Sources @($common, $unitTests) -ExtraFlags $testFlags
    Invoke-MemBridgeCompile -Output $processTestOutput -Sources @($common, $processTests) -ExtraFlags $testFlags
    $outputs += @($workerTestOutput, $gatewayTestOutput, $unitTestOutput, $processTestOutput)
}

$manifestLines = @()
foreach ($output in $outputs) {
    $file = Get-Item -LiteralPath $output
    $hash = Get-FileHash -LiteralPath $output -Algorithm SHA256
    Write-Host "Built $($file.FullName) ($($file.Length) bytes)"
    Write-Host "SHA256 $($hash.Hash)"
    $manifestLines += "$($hash.Hash.ToLowerInvariant())  $($file.Name)"
}

$manifest = Join-Path $OutputDirectory 'SHA256SUMS.txt'
[System.IO.File]::WriteAllText(
    $manifest,
    (($manifestLines -join "`n") + "`n"),
    [System.Text.UTF8Encoding]::new($false)
)
Write-Host "Wrote $manifest"
