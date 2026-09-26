<#
  miui-thunder-links.ps1 - thunder:// (Xunlei) link toolkit for the miro OS3.0.303.0 OTA package.

  thunder:// encoding (Xunlei proprietary, trivial):
      thunder:// + base64( "AA" + <url> + "ZZ" )
  where <url> may be "https://.../file.tgz" or "https://.../file.tgz|filename.tgz"
  (the optional "|name" suffix overrides the saved filename).

  Actions:
    decode -Link <thunder://...>          decode one link
    encode -Url <https://...>             encode one link
    verify                                HEAD every mirror, print size + reachability
    links                                 print thunder:// links for all mirrors (with and without name)
    write-links -OutDir <dir>             write links.txt + one .thunder file per mirror
    launch -Which <sgp|cdnorg|bn>         hand the link to Thunder.exe directly if installed
    handler                               report whether the thunder:// protocol handler is registered

  Examples:
    pwsh -File .\miui-thunder-links.ps1 decode -Link 'thunder://QUFodHRwczov...'
    pwsh -File .\miui-thunder-links.ps1 links
    pwsh -File .\miui-thunder-links.ps1 write-links -OutDir D:\miui
#>
[CmdletBinding()]
param(
  # First positional word doubles as the action: decode | encode | verify | links | write-links | launch | handler
  [Parameter(Position = 0)]
  [string]$Target,

  # thunder:// link to decode (or second positional word)
  [Parameter(Position = 1)]
  [string]$Link,

  # https:// URL to encode
  [Parameter(Position = 2)]
  [string]$Url,

  [switch]$Verify,
  [switch]$WriteLinks,
  [switch]$Launch,
  [switch]$Handler,

  [ValidateSet('sgp', 'cdnorg', 'bn')]
  [string]$Which = 'cdnorg',

  [string]$OutDir = '.'
)

$ErrorActionPreference = 'Stop'
try { [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12 } catch { }

$Base = 'miro_images_OS3.0.303.0.WOMCNXM_20260407.0000.00_16.0_cn_ef85ef4dec.tgz'
$Mirrors = [ordered]@{
  sgp    = "https://bkt-sgp-miui-ota-update-alisgp.oss-ap-southeast-1.aliyuncs.com/OS3.0.303.0.WOMCNXM/$Base"
  cdnorg = "https://cdnorg.d.miui.com/OS3.0.303.0.WOMCNXM/$Base"
  bn     = "https://bn.d.miui.com/OS3.0.303.0.WOMCNXM/$Base"
}
$UA = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36'

function ConvertTo-ThunderLink {
  param([Parameter(Mandatory)][string]$Target)
  $payload = 'AA' + $Target + 'ZZ'
  return 'thunder://' + [Convert]::ToBase64String([Text.Encoding]::ASCII.GetBytes($payload))
}

function ConvertFrom-ThunderLink {
  param([Parameter(Mandatory)][string]$ThunderLink)
  $s = $ThunderLink.Trim()
  if (-not $s.StartsWith('thunder://')) { throw 'not a thunder:// link' }
  $b64 = $s.Substring('thunder://'.Length)
  $pad = $b64.Length % 4
  if ($pad -ne 0) { $b64 = $b64 + ('=' * (4 - $pad)) }
  $raw = [Text.Encoding]::ASCII.GetString([Convert]::FromBase64String($b64))
  if ($raw.StartsWith('AA')) { $raw = $raw.Substring(2) }
  if ($raw.EndsWith('ZZ')) { $raw = $raw.Substring(0, $raw.Length - 2) }
  if ($raw -match '^([a-zA-Z][a-zA-Z0-9+.-]*)://') {
    $parts = $raw -split '\|', 2
    return [pscustomobject]@{
      Url          = $parts[0]
      FileName     = if ($parts.Count -gt 1) { $parts[1] } else { '' }
      Scheme       = $Matches[1]
      RawPayload   = 'AA' + $raw + 'ZZ'
    }
  }
  # ed2k / magnet / ftp style payloads carry no scheme prefix
  return [pscustomobject]@{ Url = $raw; FileName = ''; Scheme = 'ed2k-or-other'; RawPayload = 'AA' + $raw + 'ZZ' }
}

function Get-FileSize {
  param([string]$Target)
  $raw = & curl.exe -sSI -A $UA --max-time 30 --no-progress-meter $Target 2>&1
  $code = $null; $len = 0L; $type = ''
  foreach ($line in $raw) {
    $l = ($line | Out-String).Trim()
    if ($l -match '^HTTP/[\d.]+\s+(\d{3})') { $code = [int]$Matches[1] }
    if ($l -match '(?i)^content-length:\s*(\d+)') { $len = [long]$Matches[1] }
    if ($l -match '(?i)^content-type:\s*(.+)$') { $type = $Matches[1].Trim() }
  }
  [pscustomobject]@{ Status = $code; Length = $len; ContentType = $type }
}

function Get-DefaultThunderExe {
  $cands = @()
  foreach ($k in 'HKLM:\SOFTWARE\Thunder Network','HKLM:\SOFTWARE\WOW6432Node\Thunder Network','HKCU:\SOFTWARE\Thunder Network') {
    if (Test-Path $k) {
      Get-ChildItem $k -Recurse -ErrorAction SilentlyContinue | ForEach-Object {
        $p = (Get-ItemProperty $_.PSPath -ErrorAction SilentlyContinue)
        foreach ($n in 'ExePath','Path','InstallPath','ProgramPath') {
          if ($p -and $p.$n -and (Test-Path -LiteralPath $p.$n)) { $cands += $p.$n }
        }
      }
    }
  }
  foreach ($c in @("$env:ProgramFiles\Thunder Network","${env:ProgramFiles(x86)}\Thunder Network","$env:LOCALAPPDATA\Thunder Network")) {
    if (Test-Path -LiteralPath $c) {
      $cands += (Get-ChildItem -LiteralPath $c -Recurse -Filter 'Thunder*.exe' -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName)
      $cands += (Get-ChildItem -LiteralPath $c -Recurse -Filter 'Program\Thunder.exe' -ErrorAction SilentlyContinue | Select-Object -ExpandProperty FullName)
    }
  }
  $hit = $cands | Where-Object { $_ -and (Test-Path -LiteralPath $_) } | Select-Object -Unique -First 1
  return $hit
}

function Get-ThunderHandler {
  $out = @()
  foreach ($k in 'HKLM:\SOFTWARE\Classes\thunder\shell\open\command','HKCU:\SOFTWARE\Classes\thunder\shell\open\command') {
    if (Test-Path $k) { $out += [pscustomobject]@{ Key = $k; Command = (Get-ItemProperty $k -ErrorAction SilentlyContinue).'(default)' } }
  }
  return $out
}

# Action resolution is explicit so every invocation style works:
#   pwsh -File .\miui-thunder-links.ps1 links
#   pwsh -File .\miui-thunder-links.ps1 decode 'thunder://...'
#   pwsh -File .\miui-thunder-links.ps1 -Verify
#   & .\miui-thunder-links.ps1 -Url https://... -OutDir D:\miui
$Action = 'links'
$word = if ($Target) { $Target.Trim().ToLowerInvariant() } else { '' }
switch ($word) {
  'decode'      { $Action = 'decode' }
  'encode'      { $Action = 'encode' }
  'verify'      { $Action = 'verify' }
  'links'       { $Action = 'links' }
  'write-links' { $Action = 'writelinks' }
  'writelinks'  { $Action = 'writelinks' }
  'launch'      { $Action = 'launch' }
  'handler'     { $Action = 'handler' }
  default {
    # no action word given: infer from the arguments themselves
    if ($word.StartsWith('thunder://')) { $Action = 'decode'; if (-not $Link) { $Link = $Target } }
    elseif ($word.StartsWith('http'))   { $Action = 'encode'; if (-not $Url)  { $Url  = $Target } }
    elseif ($PSBoundParameters.ContainsKey('Verify'))     { $Action = 'verify' }
    elseif ($PSBoundParameters.ContainsKey('WriteLinks')) { $Action = 'writelinks' }
    elseif ($PSBoundParameters.ContainsKey('Launch'))     { $Action = 'launch' }
    elseif ($PSBoundParameters.ContainsKey('Handler'))    { $Action = 'handler' }
    elseif ($PSBoundParameters.ContainsKey('Link'))       { $Action = 'decode' }
    elseif ($PSBoundParameters.ContainsKey('Url'))        { $Action = 'encode' }
  }
}
if ($PSBoundParameters.ContainsKey('Verify') -and $Action -eq 'links')  { $Action = 'verify' }
if ($PSBoundParameters.ContainsKey('WriteLinks'))  { $Action = 'writelinks' }
if ($PSBoundParameters.ContainsKey('Launch'))      { $Action = 'launch' }
if ($PSBoundParameters.ContainsKey('Handler'))     { $Action = 'handler' }
if ($PSBoundParameters.ContainsKey('Link') -and $Action -eq 'links')    { $Action = 'decode' }
if ($PSBoundParameters.ContainsKey('Url') -and $Action -eq 'links')     { $Action = 'encode' }

# positional spill-over: "encode <url>" lands the url in $Link, "decode" alone in $Target
if ($Action -eq 'encode' -and -not $Url -and $Link) { $Url = $Link; $Link = $null }
if ($Action -eq 'decode' -and -not $Link -and $Target -and $Target.StartsWith('thunder://')) { $Link = $Target }

if ($Action -eq 'decode' -and -not $Link) { throw 'decode needs a thunder:// link' }
if ($Action -eq 'encode' -and -not $Url)  { throw 'encode needs an https:// URL' }

switch ($Action) {
  'decode' {
    $d = ConvertFrom-ThunderLink -ThunderLink $Link
    Write-Host ("url       : {0}" -f $d.Url)
    Write-Host ("filename  : {0}" -f $(if ($d.FileName) { $d.FileName } else { '(not pinned, client uses url basename)' }))
    Write-Host ("scheme    : {0}" -f $d.Scheme)
    Write-Host ("payload   : {0}" -f $d.RawPayload)
    $rt = ConvertTo-ThunderLink -Target $d.Url
    Write-Host ("round-trip: {0}" -f $(if ($rt -eq $Link.Trim()) { 'identical' } else { 'differs (link carried a filename or padding variant)' }))
  }
  'encode' {
    Write-Host (ConvertTo-ThunderLink -Target $Url)
  }
  'verify' {
    foreach ($k in $Mirrors.Keys) {
      $i = Get-FileSize -Target $Mirrors[$k]
      "{0,-7} http={1,-4} size={2,13:N0}  type={3}" -f $k, $(if ($i.Status) { $i.Status } else { 'ERR' }), $i.Length, $i.ContentType
    }
  }
  'links' {
    foreach ($k in $Mirrors.Keys) {
      $u = $Mirrors[$k]
      Write-Host ("--- {0} ---" -f $k)
      Write-Host ("url        : {0}" -f $u)
      Write-Host ("bare       : {0}" -f (ConvertTo-ThunderLink -Target $u))
      Write-Host ("with name  : {0}" -f (ConvertTo-ThunderLink -Target ($u + '|' + $Base)))
      Write-Host ''
    }
  }
  'writelinks' {
    if (-not (Test-Path -LiteralPath $OutDir)) { $null = New-Item -ItemType Directory -Path $OutDir -Force }
    $txt = Join-Path $OutDir 'miui-os3.0.303.0.thunder-links.txt'
    $lines = @()
    $lines += "# miro OS3.0.303.0.WOMCNXM  $Base"
    $lines += "# generated $(Get-Date -Format s)"
    $lines += ''
    foreach ($k in $Mirrors.Keys) {
      $u = $Mirrors[$k]
      $lines += "## $k"
      $lines += $u
      $lines += (ConvertTo-ThunderLink -Target $u)
      $lines += (ConvertTo-ThunderLink -Target ($u + '|' + $Base))
      $file = Join-Path $OutDir ("miui-os3.0.303.0.$k.thunder")
      Set-Content -LiteralPath $file -Value (ConvertTo-ThunderLink -Target ($u + '|' + $Base)) -Encoding ASCII -NoNewline
      $lines += "# file: $file"
      $lines += ''
    }
    Set-Content -LiteralPath $txt -Value $lines -Encoding UTF8
    Write-Host "[+] wrote $txt"
    Get-ChildItem -LiteralPath $OutDir -Filter 'miui-os3.0.303.0.*.thunder' | Select-Object Name, Length | Format-Table -AutoSize
  }
  'launch' {
    $u = $Mirrors[$Which]
    $link = ConvertTo-ThunderLink -Target ($u + '|' + $Base)
    $exe = Get-DefaultThunderExe
    $handler = Get-ThunderHandler
    if ($handler.Count -eq 0) {
      Write-Host "[!] thunder:// protocol handler is NOT registered on this machine" -ForegroundColor Yellow
    } else {
      foreach ($h in $handler) { Write-Host ("[i] handler {0} -> {1}" -f $h.Key, $h.Command) }
    }
    if (-not $exe) {
      Write-Host "[!] no Thunder.exe found; link printed below" -ForegroundColor Yellow
      Write-Host $link
      exit 3
    }
    Write-Host ("[*] starting {0}" -f $exe)
    Start-Process -FilePath $exe -ArgumentList @($link) -WindowStyle Minimized
    Write-Host "[+] handed the link to Thunder"
  }
  'handler' {
    $h = Get-ThunderHandler
    if ($h.Count -eq 0) {
      Write-Host "[!] thunder:// is not registered - clicking a thunder:// link does nothing" -ForegroundColor Yellow
    } else {
      foreach ($x in $h) { Write-Host ("{0} => {1}" -f $x.Key, $x.Command) }
    }
    $exe = Get-DefaultThunderExe
    Write-Host ("Thunder.exe: {0}" -f $(if ($exe) { $exe } else { 'not found' }))
  }
}
