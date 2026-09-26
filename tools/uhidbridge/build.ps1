param(
    [string]$NdkRoot = 'C:\Users\hxie7\android-ndk\android-ndk-r27b',
    [string]$OutputDirectory = 'D:\Neno-Ksu-GKI\build\tools\uhidbridge'
)

$ErrorActionPreference = 'Stop'
$clang = Join-Path $NdkRoot 'toolchains\llvm\prebuilt\windows-x86_64\bin\aarch64-linux-android35-clang.cmd'
$readelf = Join-Path $NdkRoot 'toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-readelf.exe'
$source = Join-Path $PSScriptRoot 'android\uhid_daemon.c'
$include = Join-Path $PSScriptRoot 'include'
$output = Join-Path $OutputDirectory 'uhid_daemon'

if (-not (Test-Path -LiteralPath $clang)) { throw "NDK compiler not found: $clang" }
if (-not (Test-Path -LiteralPath $readelf)) { throw "ELF inspector not found: $readelf" }
New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null

& $clang $source -o $output `
    '-std=gnu11' '-O2' '-fPIE' '-pie' '-D_FORTIFY_SOURCE=2' `
    '-fstack-protector-strong' '-Wl,-z,max-page-size=16384' `
    '-Wl,-z,noexecstack' '-Wall' '-Wextra' '-Werror' `
    "-I$include"
if ($LASTEXITCODE -ne 0) { throw "uhid daemon compilation failed: $LASTEXITCODE" }

$inspection = & $readelf -h -l -d $output 2>&1
$inspectionText = [string]::Join("`n", [string[]]$inspection)
if ($LASTEXITCODE -ne 0 -or $inspectionText -notmatch '(?m)^\s*Type:\s+DYN\b') {
    throw "uhid daemon is not a valid Android PIE"
}
if ($inspectionText -notmatch '\[Requesting program interpreter: /system/bin/linker64\]') {
    throw 'uhid daemon is missing the Android dynamic linker'
}

$hash = Get-FileHash -LiteralPath $output -Algorithm SHA256
Write-Host "Built $output ($((Get-Item $output).Length) bytes)"
Write-Host "SHA256 $($hash.Hash)"
Set-Content -LiteralPath (Join-Path $OutputDirectory 'SHA256SUMS.txt') `
    -Value "$($hash.Hash.ToLowerInvariant())  uhid_daemon" -Encoding ascii
