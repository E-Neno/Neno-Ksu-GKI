param(
    [string]$OutputRoot = 'D:\Neno-Ksu-GKI\build\products',
    [string]$ServerName = 'membridge.local',
    [string]$CandidateBoot,
    [string]$CandidateConfig,
    [string]$RollbackBoot,
    [string]$RollbackModuleZip,
    [string]$GoRoot = 'D:\Neno-Ksu-GKI\build\toolchains\go1.26.5\go',
    [string]$NdkRoot = 'C:\Users\hxie7\android-ndk\android-ndk-r27b',
    [string]$ExpectedRollbackModuleSha256 = 'a8bae189e8099861eaca1bc32ce28a633a74ef4e2d711e92202bda0cbc28abf4'
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
throw 'build-product.ps1 is deprecated: use build-lan-product.ps1 for the no-UHID/no-NCM SoftAP+LAN module build.'


Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

function New-NormalizedModuleZip {
    param(
        [Parameter(Mandatory)][string]$SourceDirectory,
        [Parameter(Mandatory)][string]$DestinationPath
    )

    if (Test-Path -LiteralPath $DestinationPath) {
        throw "Refusing to replace module ZIP: $DestinationPath"
    }
    $sourceRoot = [IO.Path]::GetFullPath($SourceDirectory).TrimEnd('\')
    $archive = [IO.Compression.ZipFile]::Open(
        $DestinationPath,
        [IO.Compression.ZipArchiveMode]::Create
    )
    try {
        foreach ($file in Get-ChildItem -LiteralPath $sourceRoot -File -Recurse |
                Sort-Object FullName) {
            $relative = $file.FullName.Substring($sourceRoot.Length + 1).Replace('\', '/')
            if (-not $relative -or $relative.StartsWith('/') -or $relative.Contains('../')) {
                throw "Invalid module ZIP entry path: $relative"
            }
            $entry = $archive.CreateEntry(
                $relative,
                [IO.Compression.CompressionLevel]::Optimal
            )
            $entry.LastWriteTime = $file.LastWriteTime
            $input = $file.OpenRead()
            $output = $entry.Open()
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
}

function Assert-SoftApStaging {
    param(
        [Parameter(Mandatory)][string]$StagingRoot,
        [Parameter(Mandatory)][string]$ProxyBinary,
        [Parameter(Mandatory)][string]$UhidBridgeBinary,
        [Parameter(Mandatory)][string]$Strings
    )

    $stagedRc = Join-Path $StagingRoot 'initrc\membridge.rc'
    $stagedCtl = Join-Path $StagingRoot 'system\vendor\bin\membridge-productctl'
    $stagedService = Join-Path $StagingRoot 'service.sh'
    $stagedUninstall = Join-Path $StagingRoot 'uninstall.sh'
    foreach ($required in @($stagedRc, $stagedCtl, $stagedService, $stagedUninstall)) {
        if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
            throw "SoftAP staging is missing a required file: $required"
        }
    }
    $rcSource = Get-Content -LiteralPath $stagedRc -Raw
    foreach ($service in @(
        'vendor.membridge_tls_proxy_softap',
        'vendor.uhidbridge_tls_softap',
        'vendor.membridge_softap_setup',
        'vendor.membridge_softap_teardown',
        'vendor.membridge_softap_watchdog'
    )) {
        if ($rcSource -notmatch "service $service ") {
            throw "Staged module rc is missing the SoftAP service $service"
        }
    }
    $ctlSource = Get-Content -LiteralPath $stagedCtl -Raw
    foreach ($contract in @(
        'MBRIDGE_SAP_IN',
        'MBRIDGE_SAP_OUT',
        'detect_softap_interface',
        'detect_softap_peer',
        'softap-up)',
        'softap-down-request)',
        'softap-boot-reconcile)',
        # Overlay runtime transport state contract (audit fix 20260820):
        # productctl is the single atomic publisher/remover consumed by
        # the DFM overlay watchdog on every loop.
        'OVERLAY_TRANSPORT=$DATA/overlay.transport',
        'publish_overlay_transport',
        'remove_overlay_transport'
    )) {
        if (-not $ctlSource.Contains($contract)) {
            throw "Staged productctl is missing the SoftAP contract $contract"
        }
    }
    if (-not (Get-Content -LiteralPath $stagedService -Raw).Contains('softap-boot-reconcile')) {
        throw 'Staged service.sh is missing the SoftAP boot reconcile'
    }
    if (-not (Get-Content -LiteralPath $stagedUninstall -Raw).Contains('MBRIDGE_SAP_IN')) {
        throw 'Staged uninstall.sh is missing the SoftAP firewall cleanup'
    }

    $proxyText = [string]::Join("`n", [string[]]@(& $Strings -a $ProxyBinary 2>&1))
    foreach ($literal in @(
        'listen-runtime',
        'peer-ip-file',
        '/data/vendor/membridge/softap.host-commit'
    )) {
        if (-not $proxyText.Contains($literal)) {
            throw "Staged TLS proxy is missing the SoftAP input '$literal'"
        }
    }
    $uhidText = [string]::Join("`n", [string[]]@(& $Strings -a $UhidBridgeBinary 2>&1))
    if (-not $uhidText.Contains('listen-runtime') -or -not $uhidText.Contains('peer-ip-file')) {
        throw 'Staged UHID TLS bridge is missing the SoftAP runtime inputs'
    }

    foreach ($forbidden in @('192.168.43.', '10.247.', '10.210.')) {
        foreach ($source in @($rcSource, $ctlSource)) {
            if ($source.Contains($forbidden)) {
                throw "Staged SoftAP input contains a stale fixed address: $forbidden"
            }
        }
    }
}

function Assert-KernelSuPolicySyntax {
    param([Parameter(Mandatory)][string]$Path)

    $word = '[A-Za-z0-9_-]+'
    $set = "\{\s*$word(?:\s+$word){0,99}\s*\}"
    $object = "(?:\*|$word|$set)"
    $objectNoStar = "(?:$word|$set)"
    $patterns = @(
        "^(?:allow|deny|auditallow|dontaudit)\s+$object\s+$object\s+$object\s+$object\s*;?$",
        "^(?:allowxperm|auditallowxperm|dontauditxperm)\s+$object\s+$object\s+$object\s+$word\s+$object\s*;?$",
        "^type\s+$word(?:\s+$word)?\s*;?$",
        "^(?:typeattribute|attradd)\s+$objectNoStar\s+$objectNoStar\s*;?$",
        "^attribute\s+$word\s*;?$",
        "^(?:type_transition|name_transition)\s+$word\s+$word\s+$word\s+$word(?:\s+$word)?\s*;?$",
        "^(?:type_change|type_member)\s+$word\s+$word\s+$word\s+$word\s*;?$",
        "^(?:permissive|enforce)\s+$objectNoStar\s*;?$",
        "^genfscon\s+$word\s+$word\s+$word\s*;?$"
    )

    $lineNumber = 0
    foreach ($rawLine in [IO.File]::ReadAllLines($Path)) {
        $lineNumber++
        $line = $rawLine.Trim()
        if (-not $line) {
            continue
        }
        if ($line.StartsWith('#')) {
            if ($line.Contains(';')) {
                throw "KernelSU comment must not contain a semicolon at ${Path}:$lineNumber`: $line"
            }
            continue
        }
        if (-not ($patterns | Where-Object { $line -match $_ })) {
            throw "Unsupported KernelSU sepolicy syntax at ${Path}:$lineNumber`: $line"
        }
    }
}

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$template = Join-Path $repoRoot 'tools\membridge\android\ksu-module'
$v2Build = Join-Path $repoRoot 'tools\membridge\v2\build.ps1'
$tlsBuild = Join-Path $repoRoot 'tools\membridge\tlsproxy\build.ps1'
$hwbpBuild = Join-Path $repoRoot 'tools\hwbp\build.ps1'
$uhidBuild = Join-Path $repoRoot 'tools\uhidbridge\build.ps1'
$uhidTlsBuild = Join-Path $repoRoot 'tools\uhidbridge\build-tls.ps1'
$proxy = Join-Path $repoRoot 'build\tools\membridge_tls_proxy'
$pki = Join-Path $repoRoot 'build\tools\membridge_pki.exe'
$worker = Join-Path $repoRoot 'build\tools\membridge-v2\membridge_worker'
$gateway = Join-Path $repoRoot 'build\tools\membridge-v2\membridge_gateway'
$hwbp = Join-Path $repoRoot 'build\tools\hwbp_client'
$uhidDaemon = Join-Path $repoRoot 'build\tools\uhidbridge\uhid_daemon'
$uhidTlsBridge = Join-Path $repoRoot 'build\tools\uhidbridge\uhid_tls_bridge'
$strings = Join-Path $NdkRoot `
    'toolchains\llvm\prebuilt\windows-x86_64\bin\llvm-strings.exe'
if (-not (Test-Path -LiteralPath $strings -PathType Leaf)) {
    throw "Android NDK string inspector is missing: $strings"
}
$expectedRollbackHash = 'a12f554bbd7fa83596e801cc99f435c4c334016a0574fe998a2ae6aa8b4771b4'

if (-not $CandidateBoot) {
    $CandidateBoot = Join-Path $repoRoot 'build\boot-images\candidates\boot-sukisu-gki-susfs-stage17-hwbp-unified-20260720-061904.img'
}
if (-not $CandidateConfig) {
    $CandidateConfig = Join-Path $repoRoot 'build\configs\membridge-hwbp-unified-20260720-061904.config'
}
if (-not $RollbackBoot) {
    $RollbackBoot = Join-Path $repoRoot 'build\boot-images\candidates\boot-sukisu-gki-susfs-stage9-clean-ksu88-memrw-batch-20260714.img'
}
if (-not $RollbackModuleZip) {
    $RollbackModuleZip = Join-Path $repoRoot 'build\products\membridge-hwbp-product-20260718-004104\membridge-hwbp-product.zip'
}

foreach ($required in @($template, $CandidateBoot, $CandidateConfig, $RollbackBoot, $RollbackModuleZip)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf) -and $required -ne $template) {
        throw "Required product input is missing: $required"
    }
}
if (-not (Test-Path -LiteralPath $template -PathType Container)) {
    throw "Module template is missing: $template"
}
$policyTemplate = Join-Path $template 'sepolicy.rule'
if (-not (Test-Path -LiteralPath $policyTemplate -PathType Leaf)) {
    throw "Module policy is missing: $policyTemplate"
}
Assert-KernelSuPolicySyntax -Path $policyTemplate

$rollbackHash = (Get-FileHash -LiteralPath $RollbackBoot -Algorithm SHA256).Hash.ToLowerInvariant()
if ($rollbackHash -ne $expectedRollbackHash) {
    throw "Rollback boot hash mismatch: $rollbackHash"
}
$rollbackModuleHash = (Get-FileHash -LiteralPath $RollbackModuleZip -Algorithm SHA256).Hash.ToLowerInvariant()
if ($rollbackModuleHash -ne $ExpectedRollbackModuleSha256.ToLowerInvariant()) {
    throw "Rollback module hash mismatch: $rollbackModuleHash"
}
foreach ($requiredConfig in @(
        'CONFIG_MEM_RW=y',
        'CONFIG_ANDROID_HWBP=y',
        'CONFIG_ANDROID_HWBP_MEM_READ=y',
        'CONFIG_KSU=y',
        'CONFIG_KSU_SUSFS=y'
    )) {
    if (-not (Select-String -LiteralPath $CandidateConfig -SimpleMatch -Quiet -Pattern $requiredConfig)) {
        throw "Candidate config is missing $requiredConfig"
    }
}
if ((Get-FileHash -LiteralPath $CandidateBoot -Algorithm SHA256).Hash -eq
    (Get-FileHash -LiteralPath $RollbackBoot -Algorithm SHA256).Hash) {
    throw 'Candidate boot must differ from rollback boot'
}

& $v2Build -NdkRoot $NdkRoot -BuildTests `
    -ProductionGatewayPath '/data/vendor/membridge/bin/membridge_gateway'
& $tlsBuild -GoRoot $GoRoot -NdkRoot $NdkRoot
& $hwbpBuild -NdkRoot $NdkRoot
& $uhidBuild -NdkRoot $NdkRoot
& $uhidTlsBuild -Go (Join-Path $GoRoot 'bin\go.exe')

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$productRoot = Join-Path $OutputRoot "membridge-hwbp-product-$stamp"
$staging = Join-Path $productRoot 'module'
$pairing = Join-Path $productRoot 'pairing'
$zip = Join-Path $productRoot 'membridge-hwbp-product.zip'
$rollbackModulePackaged = Join-Path $productRoot 'membridge-hwbp-rollback.zip'

if (Test-Path -LiteralPath $productRoot) {
    throw "Refusing to replace product output: $productRoot"
}
New-Item -ItemType Directory -Path $productRoot | Out-Null
try {
    Copy-Item -LiteralPath $template -Destination $staging -Recurse
    # Rollback/evidence copies must never ship inside the module ZIP.
    Get-ChildItem -LiteralPath $staging -Recurse -File | Where-Object {
        $_.Name.Contains('.pre-')
    } | Remove-Item -Force

    & $pki --output $pairing --server-name $ServerName `
        --server-ip 127.0.0.1 --server-ip 192.168.42.1
    if ($LASTEXITCODE -ne 0) {
        throw "PKI generation failed with exit code $LASTEXITCODE"
    }

    $vendorBin = Join-Path $staging 'system\vendor\bin'
    $device = Join-Path $staging 'device'
    $bootDir = Join-Path $productRoot 'boot'
    New-Item -ItemType Directory -Force -Path $vendorBin, $device, $bootDir | Out-Null
    Copy-Item -LiteralPath $worker -Destination (Join-Path $vendorBin 'membridge_worker')
    Copy-Item -LiteralPath $gateway -Destination (Join-Path $vendorBin 'membridge_gateway')
    Copy-Item -LiteralPath $proxy -Destination (Join-Path $vendorBin 'membridge_tls_proxy')
    Copy-Item -LiteralPath $uhidDaemon -Destination (Join-Path $vendorBin 'uhid_daemon')
    Copy-Item -LiteralPath $uhidTlsBridge -Destination (Join-Path $vendorBin 'uhid_tls_bridge')
    Copy-Item -LiteralPath $hwbp -Destination (Join-Path $vendorBin 'hwbp_client')
    Copy-Item -LiteralPath (Join-Path $pairing 'device\membridge.token') -Destination $device
    Copy-Item -LiteralPath (Join-Path $pairing 'device\ca-cert.pem') -Destination $device
    Copy-Item -LiteralPath (Join-Path $pairing 'device\server-cert.pem') -Destination $device
    Copy-Item -LiteralPath (Join-Path $pairing 'device\server-key.pem') -Destination $device
    Copy-Item -LiteralPath (Join-Path $pairing 'device\client-allowlist.txt') -Destination $device
    $workerBytes = [Text.Encoding]::ASCII.GetString(
        [IO.File]::ReadAllBytes((Join-Path $vendorBin 'membridge_worker'))
    )
    if (-not $workerBytes.Contains('/data/vendor/membridge/bin/membridge_gateway') -or
        $workerBytes.Contains('/vendor/bin/membridge_gateway')) {
        throw 'Staged worker gateway path does not match the data-directory production contract'
    }
    Assert-SoftApStaging -StagingRoot $staging `
        -ProxyBinary (Join-Path $vendorBin 'membridge_tls_proxy') `
        -UhidBridgeBinary (Join-Path $vendorBin 'uhid_tls_bridge') `
        -Strings $strings
    $candidatePackaged = Join-Path $bootDir 'boot-candidate.img'
    $rollbackPackaged = Join-Path $bootDir 'boot-rollback-stage9.img'
    $configPackaged = Join-Path $bootDir 'candidate.config'
    Copy-Item -LiteralPath $CandidateBoot -Destination $candidatePackaged
    Copy-Item -LiteralPath $RollbackBoot -Destination $rollbackPackaged
    Copy-Item -LiteralPath $RollbackModuleZip -Destination $rollbackModulePackaged
    Copy-Item -LiteralPath $CandidateConfig -Destination $configPackaged
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'README.md') -Destination (Join-Path $productRoot 'README.md')

    New-NormalizedModuleZip -SourceDirectory $staging -DestinationPath $zip

    $manifestFiles = @(
        $zip,
        $rollbackModulePackaged,
        $candidatePackaged,
        $rollbackPackaged,
        $configPackaged,
        $worker,
        $gateway,
        $proxy,
        $uhidDaemon,
        $uhidTlsBridge,
        $hwbp
    )
    $manifest = foreach ($path in $manifestFiles) {
        $hash = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
        "$hash  $([IO.Path]::GetFileName($path))"
    }
    [IO.File]::WriteAllText(
        (Join-Path $productRoot 'SHA256SUMS.txt'),
        (($manifest -join "`n") + "`n"),
        [Text.UTF8Encoding]::new($false)
    )
} catch {
    $resolvedOutput = [IO.Path]::GetFullPath($OutputRoot).TrimEnd('\') + '\'
    $resolvedProduct = [IO.Path]::GetFullPath($productRoot)
    if ($resolvedProduct.StartsWith($resolvedOutput, [StringComparison]::OrdinalIgnoreCase) -and
        (Test-Path -LiteralPath $resolvedProduct)) {
        Remove-Item -LiteralPath $resolvedProduct -Recurse -Force
    }
    throw
}

Write-Host "PRODUCT_ROOT=$productRoot"
Write-Host "MODULE_ZIP=$zip"
Write-Host "ROLLBACK_MODULE_ZIP=$rollbackModulePackaged"
Write-Host "HOST_PAIRING=$(Join-Path $pairing 'host')"
