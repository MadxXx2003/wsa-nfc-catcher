param(
    [string]$AdbPath = "adb"
)

$ErrorActionPreference = "Stop"

if (-not (Get-Command $AdbPath -ErrorAction SilentlyContinue) -and
    -not (Test-Path -LiteralPath $AdbPath)) {
    throw "ADB not found: $AdbPath"
}

Write-Host "Streaming WsaNfcOverride logs. Press Ctrl+C to stop."
& $AdbPath logcat -v time -s WsaNfcOverride
if ($LASTEXITCODE -ne 0) {
    throw "adb logcat exited with code $LASTEXITCODE"
}
