param(
    [string]$GoRoot = 'D:\Neno-Ksu-GKI\build\toolchains\go1.26.5\go',
    [string]$OutputDirectory = 'D:\Neno-Ksu-GKI\build\tools'
)

$ErrorActionPreference = 'Stop'
$go = Join-Path $GoRoot 'bin\go.exe'
$gofmt = Join-Path $GoRoot 'bin\gofmt.exe'
if (-not (Test-Path -LiteralPath $go) -or -not (Test-Path -LiteralPath $gofmt)) {
    throw 'Go toolchain is missing; run bootstrap-go.ps1 first'
}

$sourceFiles = Get-ChildItem -LiteralPath $PSScriptRoot -Recurse -Filter '*.go' |
    ForEach-Object FullName
$formatDiff = & $gofmt -d @sourceFiles
if ($LASTEXITCODE -gt 1) {
    throw "gofmt failed with exit code $LASTEXITCODE"
}
if ($formatDiff) {
    $formatDiff | Write-Host
    throw 'Go source is not gofmt-clean'
}

Push-Location $PSScriptRoot
try {
    $savedGoMaxProcs = $env:GOMAXPROCS
    $env:GOMAXPROCS = '1'
    & $go test -p=1 -count=1 ./...
    if ($LASTEXITCODE -ne 0) {
        throw "go test failed with exit code $LASTEXITCODE"
    }
    & $go vet -p=1 ./...
    if ($LASTEXITCODE -ne 0) {
        throw "go vet failed with exit code $LASTEXITCODE"
    }

    New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null
    $proxy = Join-Path $OutputDirectory 'membridge_tls_proxy'
    $pki = Join-Path $OutputDirectory 'membridge_pki.exe'

    $savedEnvironment = @{
        CGO_ENABLED = $env:CGO_ENABLED
        GOOS = $env:GOOS
        GOARCH = $env:GOARCH
        GOARM64 = $env:GOARM64
    }
    try {
        $env:CGO_ENABLED = '0'
        $env:GOOS = 'linux'
        $env:GOARCH = 'arm64'
        $env:GOARM64 = 'v8.0'
        & $go build -p=1 -trimpath -ldflags '-s -w -buildid=' -o $proxy .\cmd\membridge-tls-proxy
        if ($LASTEXITCODE -ne 0) {
            throw "ARM64 proxy build failed with exit code $LASTEXITCODE"
        }

        $env:GOOS = 'windows'
        $env:GOARCH = 'amd64'
        Remove-Item Env:GOARM64 -ErrorAction SilentlyContinue
        & $go build -p=1 -trimpath -ldflags '-s -w -buildid=' -o $pki .\cmd\membridge-pki
        if ($LASTEXITCODE -ne 0) {
            throw "Windows PKI build failed with exit code $LASTEXITCODE"
        }
    } finally {
        foreach ($name in $savedEnvironment.Keys) {
            $value = $savedEnvironment[$name]
            if ($null -eq $value) {
                Remove-Item "Env:$name" -ErrorAction SilentlyContinue
            } else {
                Set-Item "Env:$name" $value
            }
        }
    }

    foreach ($artifact in @($proxy, $pki)) {
        $file = Get-Item -LiteralPath $artifact
        $hash = Get-FileHash -LiteralPath $artifact -Algorithm SHA256
        Write-Host "Built $($file.FullName) ($($file.Length) bytes)"
        Write-Host "SHA256 $($hash.Hash)"
    }
} finally {
    if ($null -eq $savedGoMaxProcs) {
        Remove-Item Env:GOMAXPROCS -ErrorAction SilentlyContinue
    } else {
        $env:GOMAXPROCS = $savedGoMaxProcs
    }
    Pop-Location
}
