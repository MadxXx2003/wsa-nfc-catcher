param(
    [string]$AdbPath = "adb",
    [string]$LldbServer = "/data/local/tmp/lldb-server",
    [int]$Port = 5039
)

$ErrorActionPreference = "Stop"

if (-not (Get-Command $AdbPath -ErrorAction SilentlyContinue) -and
    -not (Test-Path -LiteralPath $AdbPath)) {
    throw "ADB not found: $AdbPath"
}

Write-Host "Forwarding tcp:$Port to the WSA device..."
& $AdbPath forward "tcp:$Port" "tcp:$Port"
if ($LASTEXITCODE -ne 0) { throw "adb forward failed" }

Write-Host "Waiting for WsaNfcCatcher to stop com.android.nfc."
Write-Host "Now force-stop NFC from another PowerShell window."

$pattern = 'CAUGHT\s+com\.android\.nfc\s+pid=(\d+)'
$hit = & $AdbPath logcat -T 1 -s WsaNfcCatcher | Where-Object { $_ -match $pattern } | Select-Object -First 1

if (-not $hit) {
    throw "Logcat ended without an NFC catcher event."
}

$match = [regex]::Match([string]$hit, $pattern)
if (-not $match.Success) {
    throw "Could not parse the caught NFC PID from: $hit"
}

$targetPid = $match.Groups[1].Value
Write-Host "Caught NFC PID $targetPid. Starting device-side LLDB server on :$Port."

& $AdbPath shell "$LldbServer gdbserver :$Port --attach $targetPid"
if ($LASTEXITCODE -ne 0) {
    throw "lldb-server exited with code $LASTEXITCODE"
}
