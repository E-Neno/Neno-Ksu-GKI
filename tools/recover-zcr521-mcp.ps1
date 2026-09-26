[CmdletBinding()]
param(
    [int]$WaitSeconds = 45,
    [string]$AdbPath = 'D:\Apps\AndroidPlatformTools\platform-tools\adb.exe'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $AdbPath)) {
    throw "ADB not found: $AdbPath"
}

$devices = & $AdbPath devices 2>&1
$serial = ($devices | ForEach-Object {
    if ($_ -match '^([^\s]+)\s+device(?:\s|$)') { $Matches[1] }
} | Select-Object -First 1)
if (-not $serial) {
    throw 'No authorized USB ADB device is available. Connect and authorize the ZCR521 device, then rerun this script.'
}

$remoteScript = @'
#!/system/bin/sh
set -u
MOD=''
for candidate in /data/adb/modules/zcr521.android.mcp /data/adb/modules_update/zcr521.android.mcp; do
  if [ -r "$candidate/common.sh" ]; then
    MOD="$candidate"
    break
  fi
done
if [ -z "$MOD" ]; then
  echo 'ERROR: zcr521.android.mcp module is not installed.' >&2
  exit 20
fi
ZCR_MODDIR="$MOD"
. "$MOD/common.sh"
zcr_stop_supervisor || true
rm -f "$ZCR_MANUAL_STOP" "$ZCR_CRASH_BLOCK"
zcr_start_supervisor force
sleep 3
printf '\n--- listener ---\n'
if command -v ss >/dev/null 2>&1; then
  ss -ltnp 2>/dev/null | grep -E '[:.]5322([[:space:]]|$)' || true
elif command -v netstat >/dev/null 2>&1; then
  netstat -ltn 2>/dev/null | grep -E '[:.]5322([[:space:]]|$)' || true
fi
printf '\n--- supervisor log tail ---\n'
tail -n 40 /data/adb/zcr521-mcp/logs/supervisor.log 2>/dev/null || true
'@

$localTemp = Join-Path $env:TEMP ('recover-zcr521-mcp-{0}.sh' -f [guid]::NewGuid().ToString('N'))
$remoteTemp = '/data/local/tmp/recover-zcr521-mcp.sh'
try {
    [IO.File]::WriteAllText($localTemp, $remoteScript, [Text.UTF8Encoding]::new($false))
    & $AdbPath -s $serial push $localTemp $remoteTemp | Out-Host
    & $AdbPath -s $serial shell su -c "sh $remoteTemp"
    if ($LASTEXITCODE -ne 0) { throw "Phone-side recovery returned exit code $LASTEXITCODE" }
}
finally {
    Remove-Item -LiteralPath $localTemp -Force -ErrorAction SilentlyContinue
    & $AdbPath -s $serial shell su -c "rm -f $remoteTemp" 2>$null | Out-Null
}

$discoveryScript = Join-Path $PSScriptRoot 'membridge\lifecycle\softap-discovery.ps1'
$discovery = & $discoveryScript -Command resolve -Ssid 'REDMI K80 Pro' | ConvertFrom-Json
$gateway = [string]$discovery.gateway
$deadline = [DateTime]::UtcNow.AddSeconds($WaitSeconds)
$status = $null
while ([DateTime]::UtcNow -lt $deadline) {
    try {
        $response = Invoke-WebRequest -UseBasicParsing -TimeoutSec 5 -Uri "http://$($gateway):5322/status"
        $status = $response.Content | ConvertFrom-Json
        break
    }
    catch {
        Start-Sleep -Seconds 2
    }
}
if (-not $status) { throw "Service did not become reachable at http://$($gateway):5322/status within $WaitSeconds seconds." }

$statusProps = @{}
foreach ($property in $status.PSObject.Properties) { $statusProps[$property.Name] = $property.Value }
[pscustomobject]@{
    serial = $serial
    gateway = $gateway
    httpStatus = [int]$response.StatusCode
    responseProperties = $statusProps
    anonymousRootWarning = $response.Headers['X-ZCR521-Anonymous-Root-Warning']
} | ConvertTo-Json -Compress -Depth 5
