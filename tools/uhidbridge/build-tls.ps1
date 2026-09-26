param(
    [string]$Go = 'go',
    [string]$OutputDirectory = 'D:\Neno-Ksu-GKI\build\tools\uhidbridge'
)

$ErrorActionPreference = 'Stop'
$moduleRoot = Join-Path $PSScriptRoot '..\membridge\tlsproxy'
New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null
$output = Join-Path $OutputDirectory 'uhid_tls_bridge'

$env:GOOS = 'android'
$env:GOARCH = 'arm64'
$env:CGO_ENABLED = '0'
Push-Location $moduleRoot
try {
    & $Go build -trimpath -ldflags '-s -w -buildid=' -o $output './cmd/uhid-tls-bridge'
    if ($LASTEXITCODE -ne 0) { throw "UHID TLS bridge build failed: $LASTEXITCODE" }
} finally {
    Pop-Location
    Remove-Item Env:GOOS -ErrorAction SilentlyContinue
    Remove-Item Env:GOARCH -ErrorAction SilentlyContinue
    Remove-Item Env:CGO_ENABLED -ErrorAction SilentlyContinue
}

$hash = Get-FileHash -LiteralPath $output -Algorithm SHA256
Write-Host "Built $output ($((Get-Item $output).Length) bytes)"
Write-Host "SHA256 $($hash.Hash)"
