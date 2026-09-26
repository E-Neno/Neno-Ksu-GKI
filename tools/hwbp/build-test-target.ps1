param(
    [string]$NdkRoot = 'C:\Users\hxie7\android-ndk\android-ndk-r27b',
    [string]$Output = 'D:\Neno-Ksu-GKI\build\tools\hwbp_test_target'
)

$ErrorActionPreference = 'Stop'
$clang = Join-Path $NdkRoot 'toolchains\llvm\prebuilt\windows-x86_64\bin\aarch64-linux-android35-clang.cmd'
$source = Join-Path $PSScriptRoot 'hwbp_test_target.c'

if (-not (Test-Path -LiteralPath $clang)) {
    throw "NDK compiler not found: $clang"
}

$outputDirectory = Split-Path -Parent $Output
New-Item -ItemType Directory -Force -Path $outputDirectory | Out-Null

& $clang -O2 -fPIE -pie -Wall -Wextra -Werror `
    '-Wl,-z,max-page-size=16384' '-Wl,-z,noexecstack' `
    -o $Output $source
if ($LASTEXITCODE -ne 0) {
    throw "NDK compilation failed with exit code $LASTEXITCODE"
}

$file = Get-Item -LiteralPath $Output
$hash = Get-FileHash -LiteralPath $Output -Algorithm SHA256
Write-Host "Built $($file.FullName) ($($file.Length) bytes)"
Write-Host "SHA256 $($hash.Hash)"
