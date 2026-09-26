$ErrorActionPreference = 'Stop'
$out = $env:ZCR521_TEST_HOOK_OUT
if (-not $out) { throw 'ZCR521_TEST_HOOK_OUT is not set' }
$record = [ordered]@{
    phase         = $env:ZCR521_FIREWALL_PHASE
    listenAddress = $env:ZCR521_FIREWALL_LISTEN_ADDRESS
    listenPort    = $env:ZCR521_FIREWALL_LISTEN_PORT
    allow         = $env:ZCR521_FIREWALL_ALLOW
    tokenRequired = $env:ZCR521_FIREWALL_TOKEN_REQUIRED
}
Set-Content -LiteralPath $out -Value ($record | ConvertTo-Json -Compress) -Encoding utf8NoBOM
Write-Output 'fixture firewall hook applied'
