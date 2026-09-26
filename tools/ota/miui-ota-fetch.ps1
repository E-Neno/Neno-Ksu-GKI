<#
  miui-ota-fetch.ps1 - segmented, resumable downloader for Xiaomi OTA packages.

  Why: the OS3.0.303.0.WOMCNXM (miro) tgz is 10.5 GB and the Xiaomi/Aliyun OTA
  edges serve roughly 0.1-1.0 MB/s per TCP connection, so a single-stream
  download runs for many hours and stalls completely on edge congestion.
  This script opens N range connections with session rotation, retries every
  segment with backoff, and resumes from per-segment state so a stall or a
  reboot never costs the bytes already on disk.

  Usage:
    pwsh -File .\miui-ota-fetch.ps1 -Segments 8 -OutDir D:\miui -Merge
    pwsh -File .\miui-ota-fetch.ps1 -Status
    pwsh -File .\miui-ota-fetch.ps1 -Segments 8 -Verify

  Exit codes: 0 complete, 2 incomplete after retries, 3 configuration error.
#>
[CmdletBinding()]
param(
  [ValidateSet('sgp', 'cdnorg', 'bn')]
  [string]$Mirror = 'cdnorg',
  [int]$Segments = 8,
  [string]$OutDir = '.',
  [string]$OutFile = 'miro_images_OS3.0.303.0.WOMCNXM_20260407.0000.00_16.0_cn_ef85ef4dec.tgz',
  [int]$MaxRetries = 200,
  [int]$MaxSeconds = 0,
  [int]$ConnectTimeoutSec = 30,
  [int]$StallSec = 45,
  [switch]$RotateEdges,
  [string]$EdgeIp = '',
  [switch]$Merge,
  [switch]$Verify,
  [switch]$Status,
  [switch]$Reset
)

$ErrorActionPreference = 'Stop'

$Script:Base = 'miro_images_OS3.0.303.0.WOMCNXM_20260407.0000.00_16.0_cn_ef85ef4dec.tgz'
$Script:Mirrors = [ordered]@{
  sgp    = 'https://bkt-sgp-miui-ota-update-alisgp.oss-ap-southeast-1.aliyuncs.com/OS3.0.303.0.WOMCNXM'
  cdnorg = 'https://cdnorg.d.miui.com/OS3.0.303.0.WOMCNXM'
  bn     = 'https://bn.d.miui.com/OS3.0.303.0.WOMCNXM'
}
$Script:Url = "$($Script:Mirrors[$Mirror])/$($Script:Base)"
$Script:UA = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36'

foreach ($exe in 'curl.exe') {
  if (-not (Get-Command $exe -ErrorAction SilentlyContinue)) { throw "required tool missing: $exe" }
}
try {
  [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
} catch { }

function Format-Size {
  param([long]$B)
  if ($B -ge 1GB) { return ('{0:N2} GB' -f ($B / 1GB)) }
  if ($B -ge 1MB) { return ('{0:N2} MB' -f ($B / 1MB)) }
  if ($B -ge 1KB) { return ('{0:N1} KB' -f ($B / 1KB)) }
  return "$B B"
}

function Format-Eta {
  param([double]$Seconds)
  if ($Seconds -le 0 -or [double]::IsInfinity($Seconds) -or [double]::IsNaN($Seconds)) { return '--:--:--' }
  return ([TimeSpan]::FromSeconds($Seconds)).ToString('d\d\ hh\:mm\:ss')
}

function Get-ContentLength {
  param([string]$Url)
  $raw = & curl.exe -sSI -A $Script:UA --max-time 40 --no-progress-meter $Url 2>&1
  foreach ($line in $raw) {
    $s = ($line | Out-String).Trim()
    if ($s -match '(?i)^content-length:\s*(\d+)') { return [long]$Matches[1] }
  }
  return 0L
}

function Measure-Segment {
  param([string]$Path)
  if (Test-Path -LiteralPath $Path) { return (Get-Item -LiteralPath $Path).Length }
  return 0L
}

# --- state ------------------------------------------------------------------
$stateDir = Join-Path $OutDir ("{0}.parts" -f $OutFile)
$stateFile = Join-Path $stateDir 'state.json'
$finalPath = Join-Path $OutDir $OutFile

if (-not (Test-Path -LiteralPath $OutDir)) {
  $null = New-Item -ItemType Directory -Path $OutDir -Force
}
if (-not (Test-Path -LiteralPath $stateDir)) {
  $null = New-Item -ItemType Directory -Path $stateDir -Force
}
if ($Reset -and (Test-Path -LiteralPath $stateDir)) {
  Write-Host "[*] -Reset: clearing $stateDir"
  Get-ChildItem -LiteralPath $stateDir -File -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
}

$total = 0L
if (Test-Path -LiteralPath $stateFile) {
  $state = Get-Content -LiteralPath $stateFile -Raw | ConvertFrom-Json
  $total = [long]$state.total
}
if ($total -le 0) {
  Write-Host "[*] asking $Mirror for object size ..."
  $total = Get-ContentLength -Url $Script:Url
  if ($total -le 0) { throw "could not determine Content-Length from $($Script:Url)" }
}

# Xiaomi OTA archives are single-file gzip streams; the alignment affects which
# segment holds the gzip trailer, so chunk math must stay identical across runs.
$segLen = [long][math]::Ceiling($total / [double]$Segments)
$plan = @()
for ($i = 0; $i -lt $Segments; $i++) {
  $s = [long]($i * $segLen)
  $e = [long][math]::Min($s + $segLen - 1, $total - 1)
  if ($s -gt $total - 1) { break }
  $plan += [pscustomobject]@{
    Index = $i
    Start = $s
    End   = $e
    Path  = (Join-Path $stateDir ("seg{0:d3}.bin" -f $i))
    Done  = $false
    Have  = 0L
  }
}

foreach ($p in $plan) {
  $p.Have = Measure-Segment -Path $p.Path
  $p.Done = ($p.Have -ge ($p.End - $p.Start + 1))
}

function Save-State {
  $obj = [ordered]@{
    url      = $Script:Url
    mirror   = $Mirror
    base     = $Script:Base
    total    = $total
    segments = $Segments
    updated  = (Get-Date).ToString('s')
    parts    = @($plan | ForEach-Object { [ordered]@{ i = $_.Index; start = $_.Start; end = $_.End; have = $_.Have; done = $_.Done } })
  }
  ($obj | ConvertTo-Json -Depth 5) | Set-Content -LiteralPath $stateFile -Encoding UTF8
}

if ($Status) {
  $have = ($plan | Measure-Object -Property Have -Sum).Sum
  Write-Host ("url      : {0}" -f $Script:Url)
  Write-Host ("total    : {0} ({1} bytes)" -f (Format-Size $total), $total)
  Write-Host ("on disk  : {0} ({1:N2}%)" -f (Format-Size $have), (100.0 * $have / $total))
  Write-Host ''
  $plan | ForEach-Object {
    $len = $_.End - $_.Start + 1
    $pct = if ($len -gt 0) { 100.0 * $_.Have / $len } else { 0 }
    "{0,3}  {1,14} - {2,14}  {3,8}  {4,6:N1}%  {5}" -f $_.Index, $_.Start, $_.End, (Format-Size $_.Have), $pct, $(if ($_.Done) { 'DONE' } else { 'pending' })
  }
  exit 0
}

if ($Verify) {
  if (-not (Test-Path -LiteralPath $finalPath)) { throw "no merged file at $finalPath" }
  Write-Host "[*] hashing $finalPath ..."
  $h = Get-FileHash -LiteralPath $finalPath -Algorithm SHA256
  $len = (Get-Item -LiteralPath $finalPath).Length
  Write-Host ("size   : {0} ({1} bytes)" -f (Format-Size $len), $len)
  Write-Host ("sha256 : {0}" -f $h.Hash)
  if ($len -ne $total) {
    Write-Host "[!] size mismatch against Content-Length ($total)" -ForegroundColor Red
    exit 2
  }
  Write-Host "[+] size matches the served object" -ForegroundColor Green
  exit 0
}

# --- edge pool --------------------------------------------------------------
# The three OTA edges rotate through large IP pools and throttle per client IP,
# so pinning each retry to a different resolved edge helps. -RotateEdges resolves
# the pool through DoH (the system resolver is hijacked by Clash TUN fake-ip).
$Script:UrlHost = ([uri]$Script:Url).Host
$Edges = @()
if ($EdgeIp) {
  $Edges = @($EdgeIp -split '[,;\s]+' | Where-Object { $_ -match '^\d{1,3}(\.\d{1,3}){3}$' })
} elseif ($RotateEdges) {
  Write-Host ("[*] resolving edge pool for {0} via DoH ..." -f $Script:UrlHost)
  try {
    $j = Invoke-RestMethod -Uri "https://dns.alidns.com/resolve?name=$($Script:UrlHost)&type=A" -TimeoutSec 10 -Headers @{ accept = 'application/dns-json' }
    $Edges = @($j.Answer | Where-Object { $_.type -eq 1 } | Select-Object -ExpandProperty data)
  } catch {
    Write-Host "[!] DoH lookup failed, falling back to the system resolver" -ForegroundColor Yellow
  }
  if ($Edges.Count -eq 0) {
    try {
      $Edges = @(Resolve-DnsName $Script:UrlHost -Type A -ErrorAction Stop | Where-Object { $_.IPAddress } | Select-Object -ExpandProperty IPAddress)
    } catch { $Edges = @() }
  }
  if ($Edges.Count -gt 0) { Write-Host ("[*] edges     : {0} IPs -> {1}" -f $Edges.Count, ($Edges -join ', ')) }
}

# --- download ---------------------------------------------------------------
$todo = @($plan | Where-Object { -not $_.Done })
$doneBytes = ($plan | Measure-Object -Property Have -Sum).Sum
Write-Host ("[*] mirror   : {0}  ({1})" -f $Mirror, $Script:Url)
Write-Host ("[*] object   : {0} / {1}" -f (Format-Size $total), $total)
Write-Host ("[*] segments : {0} x ~{1}, {2} remaining" -f $Segments, (Format-Size $segLen), $todo.Count)
if ($MaxSeconds -gt 0) { Write-Host ("[*] budget   : {0}s this run" -f $MaxSeconds) }

if ($todo.Count -eq 0) {
  Write-Host "[+] all segments complete" -ForegroundColor Green
} else {
  $deadline = if ($MaxSeconds -gt 0) { (Get-Date).AddSeconds($MaxSeconds) } else { [datetime]::MaxValue }
  # hard per-attempt ceiling so a wedged edge cannot pin a worker forever
  $HardCap = [int][math]::Min(900, [math]::Max(120, $StallSec * 4))
  $results = $todo | ForEach-Object -ThrottleLimit $Segments -Parallel {
    $seg = $_
    $UA = $using:Script:UA
    $Url = $using:Script:Url
    $CT = $using:ConnectTimeoutSec
    $Stall = $using:StallSec
    $Max = $using:MaxRetries
    $Deadline = $using:deadline
    $Edges = $using:Edges
    $HostName = $using:UrlHost
    $HardCap = $using:HardCap
    $Sw = [System.Diagnostics.Stopwatch]::StartNew()
    $attempt = 0
    $sessBytes = 0L
    while ((($seg.Start + $seg.Have) -le $seg.End) -and ($attempt -lt $Max) -and ((Get-Date) -lt $Deadline)) {
      $attempt++
      $from = $seg.Start + $seg.Have
      $tmp = "$($seg.Path).part"
      $null = New-Item -ItemType Directory -Path (Split-Path -Parent $seg.Path) -Force -ErrorAction SilentlyContinue
      # append request through stdout is unreliable for binary on Windows, so each
      # attempt writes a fresh partial file that is concatenated into the segment.
      $a = @(
        '-sS', '-A', $UA, '--no-progress-meter',
        '--connect-timeout', "$CT",
        '--speed-time', "$Stall", '--speed-limit', '2048',
        '--max-time', "$HardCap",
        '--range', "$from-$($seg.End)",
        '-o', $tmp
      )
      # every attempt lands on a different edge IP when a pool is available:
      # the OTA edges rate-limit per client IP, so rotating beats backing off
      if ($Edges.Count -gt 0) {
        $ip = $Edges[($seg.Index + $attempt) % $Edges.Count]
        $a += @('--resolve', "$($HostName):443:$ip")
      }
      $a += $Url
      $null = & curl.exe @a 2>&1
      if (Test-Path -LiteralPath $tmp) {
        $got = (Get-Item -LiteralPath $tmp).Length
        if ($got -gt 0) {
          $fs = [System.IO.File]::Open($seg.Path, [System.IO.FileMode]::Append, [System.IO.FileAccess]::Write, [System.IO.FileShare]::None)
          $in = [System.IO.File]::OpenRead($tmp)
          $in.CopyTo($fs)
          $in.Dispose(); $fs.Dispose()
          $seg.Have += $got
          $sessBytes += $got
        }
        Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
      }
      if (($seg.Start + $seg.Have) -gt $seg.End) { break }
      if ((Get-Date) -ge $Deadline) { break }
      $backoff = [math]::Min(30, [math]::Max(2, [int]($attempt / 2)))
      Start-Sleep -Seconds $backoff
    }
    $Sw.Stop()
    [pscustomobject]@{
      Index   = $seg.Index
      Have    = $seg.Have
      Need    = ($seg.End - $seg.Start + 1)
      Attempt = $attempt
      Seconds = [math]::Round($Sw.Elapsed.TotalSeconds, 1)
      KBps    = if ($Sw.Elapsed.TotalSeconds -gt 0) { [math]::Round(($sessBytes / 1KB) / $Sw.Elapsed.TotalSeconds, 0) } else { 0 }
    }
  }

  foreach ($r in $results) {
    $p = $plan | Where-Object { $_.Index -eq $r.Index }
    $p.Have = $r.Have
    $p.Done = ($p.Have -ge ($p.End - $p.Start + 1))
    $tag = if ($p.Done) { 'DONE' } else { 'PARTIAL' }
    "{0,3}  {1,-7}  {2,10} / {3,10}  {4,6} KB/s  attempts={5}" -f $r.Index, $tag, (Format-Size $p.Have), (Format-Size $r.Need), $r.KBps, $r.Attempt
  }
  Save-State
}

$complete = -not ($plan | Where-Object { -not $_.Done })
if (-not $complete) {
  $have = ($plan | Measure-Object -Property Have -Sum).Sum
  Write-Host ("[!] incomplete: {0} / {1} ({2:N2}%) - rerun the same command to continue" -f (Format-Size $have), (Format-Size $total), (100.0 * $have / $total)) -ForegroundColor Yellow
  exit 2
}

Write-Host "[+] all segments downloaded" -ForegroundColor Green

if ($Merge) {
  Write-Host "[*] merging into $finalPath ..."
  if (Test-Path -LiteralPath $finalPath) { Remove-Item -LiteralPath $finalPath -Force }
  $out = [System.IO.File]::Create($finalPath)
  try {
    foreach ($p in ($plan | Sort-Object Index)) {
      $in = [System.IO.File]::OpenRead($p.Path)
      try { $in.CopyTo($out) } finally { $in.Dispose() }
      Write-Host ("    + seg{0:d3}  {1}" -f $p.Index, (Format-Size $p.Have))
    }
  } finally { $out.Dispose() }
  $len = (Get-Item -LiteralPath $finalPath).Length
  if ($len -ne $total) {
    Write-Host "[!] merged size $len != expected $total" -ForegroundColor Red
    exit 2
  }
  Write-Host ("[+] merged {0} ({1} bytes)" -f (Format-Size $len), $len) -ForegroundColor Green
  $h = Get-FileHash -LiteralPath $finalPath -Algorithm SHA256
  Write-Host ("[+] sha256 {0}" -f $h.Hash)
  Write-Host "[i] segment files kept in $stateDir - delete them after you are satisfied with the merge"
}
exit 0
