param(
    [string]$Serial = '479dd1a7',
    [string]$Adb = 'D:\Apps\AndroidPlatformTools\platform-tools\adb.exe',
    [int[]]$Checkpoints = @(0, 30, 120, 300, 600),
    [switch]$Reboot,
    [string]$OutputRoot = 'D:\Neno-Ksu-GKI\findings'
)

$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Adb)) { throw "ADB not found: $Adb" }
$probe = Join-Path $PSScriptRoot 'memory-process-list.sh'
if (-not (Test-Path -LiteralPath $probe)) { throw "Process probe not found: $probe" }

function Invoke-AdbText([string[]]$Arguments, [string]$OutputPath) {
    $text = & $Adb -s $Serial @Arguments 2>&1
    if ($LASTEXITCODE -ne 0) { throw "adb failed: $($Arguments -join ' ')`n$($text -join "`n")" }
    $text | Set-Content -LiteralPath $OutputPath -Encoding utf8
}

function Get-MemValue([string]$Path, [string]$Name) {
    $m = Select-String -LiteralPath $Path -Pattern ("^" + [regex]::Escape($Name) + ":\s+(\d+)\s+kB") | Select-Object -First 1
    if ($m) { return [int64]$m.Matches[0].Groups[1].Value }
    return 0
}

if ($Reboot) {
    & $Adb -s $Serial reboot | Out-Null
    & $Adb -s $Serial wait-for-device | Out-Null
    $deadline = (Get-Date).AddMinutes(5)
    do {
        Start-Sleep -Seconds 2
        $boot = (& $Adb -s $Serial shell getprop sys.boot_completed 2>$null).Trim()
        if ((Get-Date) -gt $deadline) { throw 'Timed out waiting for sys.boot_completed=1' }
    } until ($boot -eq '1')

    Write-Output 'Boot completed. Unlock the phone once; capture starts after credential-encrypted storage is available.'
    $unlockDeadline = (Get-Date).AddMinutes(5)
    do {
        Start-Sleep -Seconds 2
        $ce = (& $Adb -s $Serial shell getprop sys.user.0.ce_available 2>$null).Trim()
        if ((Get-Date) -gt $unlockDeadline) { throw 'Timed out waiting for user 0 credential-encrypted storage to unlock' }
    } until ($ce -eq 'true')
}

& $Adb -s $Serial push $probe /data/local/tmp/memory-process-list.sh | Out-Null
& $Adb -s $Serial shell chmod 0755 /data/local/tmp/memory-process-list.sh | Out-Null

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$outDir = Join-Path $OutputRoot "memory-boot-series-$stamp"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null
$start = Get-Date
$summary = [System.Collections.Generic.List[object]]::new()

foreach ($checkpoint in ($Checkpoints | Sort-Object -Unique)) {
    $wait = $checkpoint - [int]((Get-Date) - $start).TotalSeconds
    if ($wait -gt 0) { Start-Sleep -Seconds $wait }
    $tag = ('t{0:D4}' -f $checkpoint)
    $dir = Join-Path $outDir $tag
    New-Item -ItemType Directory -Force -Path $dir | Out-Null

    Invoke-AdbText @('shell','cat','/proc/meminfo') (Join-Path $dir 'meminfo.txt')
    Invoke-AdbText @('shell','cat','/proc/vmstat') (Join-Path $dir 'vmstat.txt')
    Invoke-AdbText @('shell','sh','-c','cat /proc/pressure/cpu; cat /proc/pressure/memory; cat /proc/pressure/io') (Join-Path $dir 'pressure.txt')
    Invoke-AdbText @('shell','dumpsys','meminfo') (Join-Path $dir 'dumpsys-meminfo.txt')
    Invoke-AdbText @('shell','dumpsys','ProcessManager') (Join-Path $dir 'process-manager.txt')
    Invoke-AdbText @('exec-out','su','-c','/data/local/tmp/memory-process-list.sh') (Join-Path $dir 'processes.txt')
    Invoke-AdbText @('exec-out','su','-c','cat /proc/slabinfo') (Join-Path $dir 'slabinfo.txt')
    Invoke-AdbText @('shell','sh','-c','cat /proc/swaps; cat /sys/block/zram0/mm_stat; cat /sys/block/zram0/disksize') (Join-Path $dir 'zram.txt')
    Invoke-AdbText @('shell','dumpsys','thermalservice') (Join-Path $dir 'thermal.txt')

    $mem = Join-Path $dir 'meminfo.txt'
    $procLines = Get-Content -LiteralPath (Join-Path $dir 'processes.txt') | Where-Object { $_ -like 'PROC|*' }
    $threadTotal = 0
    foreach ($line in $procLines) {
        $parts = $line.Split('|',14)
        if ($parts.Count -ge 5) { $threadTotal += [int]$parts[4] }
    }
    $zramLine = (Get-Content -LiteralPath (Join-Path $dir 'zram.txt') | Where-Object { $_ -match '^\s*\d+\s+\d+\s+\d+' } | Select-Object -First 1)
    $zramPhysical = 0
    if ($zramLine) { $zramPhysical = [int64](($zramLine -split '\s+')[2]) }

    $summary.Add([pscustomobject]@{
        checkpoint_s = $checkpoint
        captured_at = (Get-Date).ToString('o')
        memtotal_kb = Get-MemValue $mem 'MemTotal'
        memavailable_kb = Get-MemValue $mem 'MemAvailable'
        cached_kb = Get-MemValue $mem 'Cached'
        anonpages_kb = Get-MemValue $mem 'AnonPages'
        slab_kb = Get-MemValue $mem 'Slab'
        sunreclaim_kb = Get-MemValue $mem 'SUnreclaim'
        kernelstack_kb = Get-MemValue $mem 'KernelStack'
        pagetables_kb = Get-MemValue $mem 'PageTables'
        cmafree_kb = Get-MemValue $mem 'CmaFree'
        swaptotal_kb = Get-MemValue $mem 'SwapTotal'
        swapfree_kb = Get-MemValue $mem 'SwapFree'
        process_count = $procLines.Count
        thread_count = $threadTotal
        zram_mem_used_bytes = $zramPhysical
    })
}

$summary | Export-Csv -LiteralPath (Join-Path $outDir 'summary.csv') -NoTypeInformation -Encoding utf8
$summary | ConvertTo-Json -Depth 3 | Set-Content -LiteralPath (Join-Path $outDir 'summary.json') -Encoding utf8
Write-Output "OUTPUT=$outDir"
$summary | Format-Table -AutoSize
