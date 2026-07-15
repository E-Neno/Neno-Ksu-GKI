param(
    [string]$InstallRoot = 'D:\Neno-Ksu-GKI\build\toolchains'
)

$ErrorActionPreference = 'Stop'
$version = 'go1.26.5'
$archiveName = 'go1.26.5.windows-amd64.zip'
$expectedSha256 = '97e6b2a833b6d89f9ff17d25419ac0a7e3b482a044e9ab18cdef834bd834fd38'
$installDirectory = Join-Path $InstallRoot $version
$go = Join-Path $installDirectory 'go\bin\go.exe'

if (Test-Path -LiteralPath $go) {
    & $go version
    exit $LASTEXITCODE
}
if (Test-Path -LiteralPath $installDirectory) {
    throw "Incomplete Go toolchain directory exists: $installDirectory"
}

New-Item -ItemType Directory -Force -Path $InstallRoot | Out-Null
$archive = Join-Path $InstallRoot $archiveName
Invoke-WebRequest -Uri "https://go.dev/dl/$archiveName" -OutFile $archive
$actualSha256 = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actualSha256 -ne $expectedSha256) {
    Remove-Item -LiteralPath $archive -Force
    throw "Go archive SHA256 mismatch: $actualSha256"
}

New-Item -ItemType Directory -Path $installDirectory | Out-Null
try {
    Expand-Archive -LiteralPath $archive -DestinationPath $installDirectory
} catch {
    throw "Failed to extract Go toolchain into $installDirectory`: $_"
} finally {
    Remove-Item -LiteralPath $archive -Force -ErrorAction SilentlyContinue
}

& $go version
exit $LASTEXITCODE
