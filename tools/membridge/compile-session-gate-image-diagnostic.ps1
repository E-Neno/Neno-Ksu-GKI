param(
    [string]$Distro = 'Ubuntu-D',
    [switch]$ConfirmExclusiveDistro,
    [switch]$IgnoreMemoryGuard
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$minimumFreePhysicalGiB = 6.0
$minimumFreeVirtualGiB = 10.0
$abortFreePhysicalGiB = 2.0
$abortFreeVirtualGiB = 4.0
$criticalFreePhysicalGiB = 1.0
$criticalFreeVirtualGiB = 2.0
$minimumDefaultSwapDriveFreeGiB = 20.0
$minimumRelocatedSwapDriveFreeGiB = 8.0
$minimumWorkspaceDriveFreeGiB = 40.0
$maximumBuildHours = 3.0

function Get-MemoryState {
    $os = Get-CimInstance Win32_OperatingSystem
    [pscustomobject]@{
        FreePhysicalGiB = $os.FreePhysicalMemory / 1MB
        FreeVirtualGiB = $os.FreeVirtualMemory / 1MB
    }
}

function Get-FreeDriveGiB([string]$Name) {
    $drive = Get-PSDrive -Name $Name
    return $drive.Free / 1GB
}

function ConvertTo-WslPath([string]$Path) {
    $fullPath = [System.IO.Path]::GetFullPath($Path)
    if ($fullPath -notmatch '^([A-Za-z]):\\(.*)$') {
        throw "Cannot convert path to a WSL mount path: $fullPath"
    }

    $drive = $Matches[1].ToLowerInvariant()
    $relative = $Matches[2].Replace('\', '/')
    return "/mnt/$drive/$relative"
}

function Get-Wsl2Settings([string]$Path) {
    $section = ''
    $settings = @{}

    foreach ($rawLine in Get-Content -LiteralPath $Path) {
        $line = $rawLine.Trim()
        if (-not $line -or $line.StartsWith('#') -or $line.StartsWith(';')) {
            continue
        }
        if ($line -match '^\[([^]]+)\]$') {
            $section = $Matches[1]
            continue
        }
        if ($section -ine 'wsl2' -or $line -notmatch '^([^=]+)=(.*)$') {
            continue
        }

        $key = $Matches[1].Trim().ToLowerInvariant()
        $value = $Matches[2].Trim()
        if ($settings.ContainsKey($key)) {
            throw "Duplicate [wsl2] setting in ${Path}: $key"
        }
        $settings[$key] = $value
    }

    return ,$settings
}

function Get-RunningWslDistros([string]$WslPath) {
    $startInfo = [System.Diagnostics.ProcessStartInfo]::new()
    $startInfo.FileName = $WslPath
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    $startInfo.RedirectStandardOutput = $true
    $startInfo.StandardOutputEncoding = [System.Text.Encoding]::Unicode
    foreach ($argument in @('--list', '--running', '--quiet')) {
        [void]$startInfo.ArgumentList.Add($argument)
    }

    $listProcess = [System.Diagnostics.Process]::Start($startInfo)
    try {
        if (-not $listProcess.WaitForExit(10000)) {
            $listProcess.Kill($true)
            $listProcess.WaitForExit()
            throw 'wsl.exe --list --running timed out.'
        }
        if ($listProcess.ExitCode -ne 0) {
            throw "wsl.exe --list --running returned exit code $($listProcess.ExitCode)."
        }

        $output = $listProcess.StandardOutput.ReadToEnd()
        return @($output -split '\r?\n' | ForEach-Object {
            $_.Replace("`0", '').Trim()
        } | Where-Object { $_ })
    } finally {
        $listProcess.Dispose()
    }
}

function Test-WslDistroRunning([string]$WslPath, [string]$DistroName) {
    return (Get-RunningWslDistros $WslPath) -contains $DistroName
}

function Join-CleanupError([string]$Current, [string]$Next) {
    if ($Current) {
        return "$Current; $Next"
    }
    return $Next
}

function Invoke-WslTerminate([string]$WslPath, [string]$DistroName) {
    $startInfo = [System.Diagnostics.ProcessStartInfo]::new()
    $startInfo.FileName = $WslPath
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    [void]$startInfo.ArgumentList.Add('--terminate')
    [void]$startInfo.ArgumentList.Add($DistroName)

    $terminateProcess = [System.Diagnostics.Process]::Start($startInfo)
    try {
        if (-not $terminateProcess.WaitForExit(30000)) {
            $terminateProcess.Kill($true)
            $terminateProcess.WaitForExit()
            throw "wsl.exe --terminate timed out for $DistroName."
        }
        return $terminateProcess.ExitCode
    } finally {
        $terminateProcess.Dispose()
    }
}

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$logDirectory = Join-Path $repoRoot 'build\logs'
$wslConfigPath = Join-Path $env:USERPROFILE '.wslconfig'
$wslExe = Join-Path $env:WINDIR 'System32\wsl.exe'
$scriptPath = Join-Path $PSScriptRoot 'compile-session-gate-image-diagnostic.sh'
$linuxScript = ConvertTo-WslPath $scriptPath
$workspaceDriveName = [System.IO.Path]::GetPathRoot($repoRoot).Substring(0, 1)

if (-not (Test-Path -LiteralPath $wslExe)) {
    throw "WSL executable not found: $wslExe"
}
if (-not (Test-Path -LiteralPath $wslConfigPath)) {
    throw "WSL configuration not found: $wslConfigPath"
}
if (-not $ConfirmExclusiveDistro) {
    throw "Pass -ConfirmExclusiveDistro only after confirming no other $Distro tasks will be started during the build."
}

$wslSettings = Get-Wsl2Settings $wslConfigPath
$expectedSettings = @{
    memory = '3GB'
    processors = '2'
    swap = '8GB'
}
foreach ($entry in $expectedSettings.GetEnumerator()) {
    if (-not $wslSettings.ContainsKey($entry.Key) -or
        $wslSettings[$entry.Key] -ine $entry.Value) {
        throw "Expected [wsl2] setting is not active: $($entry.Key)=$($entry.Value)"
    }
}

$swapOnWorkspaceDrive = $false
if ($wslSettings.ContainsKey('swapfile')) {
    $swapOnWorkspaceDrive = $wslSettings['swapfile'].StartsWith(
        "${workspaceDriveName}:",
        [System.StringComparison]::OrdinalIgnoreCase
    )
}
$minimumSystemDriveFreeGiB = if ($swapOnWorkspaceDrive) {
    $minimumRelocatedSwapDriveFreeGiB
} else {
    $minimumDefaultSwapDriveFreeGiB
}

$mutex = [System.Threading.Mutex]::new(
    $false,
    'Global\NenoKsuGkiMembridgeDiagnosticBuild'
)
$mutexOwned = $false
$process = $null
$started = $false
$buildSucceeded = $false
$cleanupError = $null
$primaryError = $null
$logPath = $null
$configPath = $null

try {
    try {
        $mutexOwned = $mutex.WaitOne(0)
    } catch [System.Threading.AbandonedMutexException] {
        $mutexOwned = $true
    }
    if (-not $mutexOwned) {
        throw 'Another MemBridge diagnostic build wrapper already owns the global build lock.'
    }
    if (Test-WslDistroRunning $wslExe $Distro) {
        throw "$Distro is already running; the wrapper requires exclusive ownership of that distro."
    }

    $memory = Get-MemoryState
    $systemDriveFreeGiB = Get-FreeDriveGiB 'C'
    $workspaceDriveFreeGiB = Get-FreeDriveGiB $workspaceDriveName

    if (-not $IgnoreMemoryGuard) {
        if ($memory.FreePhysicalGiB -lt $minimumFreePhysicalGiB) {
            throw ('Only {0:N2} GiB physical memory is free; at least {1:N2} GiB is required.' -f `
                $memory.FreePhysicalGiB, $minimumFreePhysicalGiB)
        }
        if ($memory.FreeVirtualGiB -lt $minimumFreeVirtualGiB) {
            throw ('Only {0:N2} GiB virtual memory is free; at least {1:N2} GiB is required.' -f `
                $memory.FreeVirtualGiB, $minimumFreeVirtualGiB)
        }
    } else {
        Write-Warning 'IgnoreMemoryGuard set: host memory thresholds and low-memory abort are disabled.'
    }
    if ($systemDriveFreeGiB -lt $minimumSystemDriveFreeGiB) {
        throw ('Only {0:N2} GiB is free on C:; at least {1:N2} GiB is required for the current WSL swap location.' -f `
            $systemDriveFreeGiB, $minimumSystemDriveFreeGiB)
    }
    if ($workspaceDriveFreeGiB -lt $minimumWorkspaceDriveFreeGiB) {
        throw ('Only {0:N2} GiB is free on {1}:; at least {2:N2} GiB is required.' -f `
            $workspaceDriveFreeGiB, $workspaceDriveName, $minimumWorkspaceDriveFreeGiB)
    }

    New-Item -ItemType Directory -Force -Path $logDirectory | Out-Null
    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    $logPath = Join-Path $logDirectory "compile-memrw-session-gate-image-diagnostic-$stamp.log"
    $configPath = Join-Path $logDirectory "memrw-session-gate-image-diagnostic-$stamp.config"
    $linuxLogPath = ConvertTo-WslPath $logPath
    $linuxConfigPath = ConvertTo-WslPath $configPath
    $bashCommand = "MEMBRIDGE_CONFIG_SNAPSHOT='$linuxConfigPath' '$linuxScript' > '$linuxLogPath' 2>&1"

    $startInfo = [System.Diagnostics.ProcessStartInfo]::new()
    $startInfo.FileName = $wslExe
    $startInfo.UseShellExecute = $false
    $startInfo.CreateNoWindow = $true
    foreach ($argument in @('-d', $Distro, '--', 'bash', '-lc', $bashCommand)) {
        [void]$startInfo.ArgumentList.Add($argument)
    }

    Write-Host "Starting bounded diagnostic build; log: $logPath"
    $process = [System.Diagnostics.Process]::Start($startInfo)
    $started = $true
    $deadline = [DateTime]::UtcNow.AddHours($maximumBuildHours)
    $lowMemorySamples = 0
    $abortReason = $null

    while (-not $process.WaitForExit(5000)) {
        if ($process.HasExited) {
            break
        }
        if ([DateTime]::UtcNow -ge $deadline) {
            $abortReason = "Diagnostic build exceeded $maximumBuildHours hours."
            break
        }

        if (-not $IgnoreMemoryGuard) {
            $memory = Get-MemoryState
            if ($process.HasExited) {
                break
            }
            if ($memory.FreePhysicalGiB -lt $criticalFreePhysicalGiB -or
                $memory.FreeVirtualGiB -lt $criticalFreeVirtualGiB) {
                $abortReason = ('Host memory reached the critical floor: {0:N2} GiB physical, {1:N2} GiB virtual free.' -f `
                    $memory.FreePhysicalGiB, $memory.FreeVirtualGiB)
                break
            }

            if ($memory.FreePhysicalGiB -lt $abortFreePhysicalGiB -or
                $memory.FreeVirtualGiB -lt $abortFreeVirtualGiB) {
                $lowMemorySamples++
            } else {
                $lowMemorySamples = 0
            }
            if ($lowMemorySamples -ge 2) {
                $abortReason = ('Host memory stayed below the abort floor: {0:N2} GiB physical, {1:N2} GiB virtual free.' -f `
                    $memory.FreePhysicalGiB, $memory.FreeVirtualGiB)
                break
            }
        }
    }

    if ($abortReason) {
        throw "Diagnostic build aborted: $abortReason"
    }
    if (-not $process.HasExited) {
        $process.WaitForExit()
    }
    if ($process.ExitCode -ne 0) {
        if (Test-Path -LiteralPath $logPath) {
            Get-Content -LiteralPath $logPath -Tail 40 | Write-Host
        }
        throw "Diagnostic build failed with exit code $($process.ExitCode)."
    }

    $buildSucceeded = $true
} catch {
    $primaryError = $_
} finally {
    if ($started) {
        $terminateExitCode = $null
        try {
            $terminateExitCode = Invoke-WslTerminate $wslExe $Distro
        } catch {
            $cleanupError = Join-CleanupError $cleanupError $_.Exception.Message
        }

        if ($process -and -not $process.HasExited -and -not $process.WaitForExit(30000)) {
            try {
                $process.Kill($true)
                $process.WaitForExit()
            } catch {
                $cleanupError = Join-CleanupError $cleanupError `
                    "The WSL launcher did not exit after terminating ${Distro}: $($_.Exception.Message)"
            }
        }

        $cleanupDeadline = [DateTime]::UtcNow.AddSeconds(30)
        try {
            while ((Test-WslDistroRunning $wslExe $Distro) -and
                [DateTime]::UtcNow -lt $cleanupDeadline) {
                Start-Sleep -Milliseconds 500
            }
            if (Test-WslDistroRunning $wslExe $Distro) {
                $cleanupError = Join-CleanupError $cleanupError `
                    "$Distro remains running after the terminate request."
            }
        } catch {
            $cleanupError = Join-CleanupError $cleanupError $_.Exception.Message
        }
        if ($null -ne $terminateExitCode -and $terminateExitCode -ne 0 -and
            -not $cleanupError) {
            $cleanupError = "wsl.exe --terminate returned exit code $terminateExitCode."
        }
    }

    if ($process) {
        $process.Dispose()
    }
    if ($mutexOwned) {
        try {
            $mutex.ReleaseMutex()
        } catch {
            $cleanupError = Join-CleanupError $cleanupError $_.Exception.Message
        }
    }
    $mutex.Dispose()
}

if ($primaryError) {
    if ($cleanupError) {
        throw "$($primaryError.Exception.Message) Cleanup also failed: $cleanupError"
    }
    throw $primaryError
}
if ($cleanupError) {
    throw $cleanupError
}
if ($buildSucceeded) {
    Write-Host 'Diagnostic Image link completed; this output must not be flashed.'
    Write-Host "Log: $logPath"
    Write-Host "Config: $configPath"
}
