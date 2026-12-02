param(
    [switch]$DryRun
)

$ErrorActionPreference = "Stop"

# Verify Administrator privileges (required to inject into AsusOSD.exe)
$identity  = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host "ERROR: capture_hashes.ps1 must be run from an Administrator PowerShell window." -ForegroundColor Red
    Write-Host "Right-click PowerShell -> 'Run as administrator', then run:"
    Write-Host "  powershell -ExecutionPolicy Bypass -File `"$PSCommandPath`""
    exit 1
}

$Root        = Split-Path -Parent $PSScriptRoot
$BuildDir    = Join-Path $Root "build"
$LoaderExe   = Join-Path $BuildDir "osd_loader.exe"
$BuildHashes = Join-Path $BuildDir "osd_hashes.txt"
$SrcHashes   = Join-Path $PSScriptRoot "osd_hashes.txt"
$LogDir      = Join-Path $env:LOCALAPPDATA "AsusBatteryNotiBlock"
$HookLog     = Join-Path $LogDir "osd_hook.log"

if (-not (Test-Path $LoaderExe)) {
    throw "Missing '$LoaderExe'. Run osd_blocker\build_x86.bat first."
}

$osdProc = Get-Process -Name "AsusOSD" -ErrorAction SilentlyContinue
if (-not $osdProc) {
    Write-Host "WARNING: AsusOSD.exe is not currently running. Start/trigger an ASUS OSD once, or ensure ASUS Optimization is running." -ForegroundColor Yellow
}

# Put hook into mode=log so all draws are recorded
$logHeader = @"
# osd_hook.dll configuration (auto-reloaded when modified)
# Temporarily set to mode=log by capture_hashes.ps1
mode=log
"@
Set-Content -Path $BuildHashes -Value $logHeader -Encoding ASCII

Write-Host ""
Write-Host "[1/3] Injecting osd_hook.dll into AsusOSD.exe..." -ForegroundColor Cyan
& $LoaderExe --once

if (-not (Test-Path $HookLog)) {
    Write-Host "Waiting briefly for osd_hook.log..."
    Start-Sleep -Seconds 1
}

$startLineCount = 0
if (Test-Path $HookLog) {
    $startLineCount = (Get-Content $HookLog).Count
}

Write-Host ""
Write-Host "[2/3] Capture charger OSD hashes" -ForegroundColor Cyan
Write-Host "  1. Unplug and re-plug (or wiggle) your charger ONCE so both Plugged-In and On-Battery OSDs appear."
Write-Host "  2. Do NOT press Fn+ESC or other ASUS hotkeys during this step."
Read-Host "Press Enter once you have triggered the charger OSD(s)"

if (-not (Test-Path $HookLog)) {
    throw "Hook log not found at '$HookLog'. Verify osd_hook.dll injected into AsusOSD.exe."
}

$allLines = Get-Content $HookLog
$newLines = if ($allLines.Count -gt $startLineCount) {
    $allLines[$startLineCount..($allLines.Count - 1)]
} else {
    @()
}

$hashes = [System.Collections.Generic.List[string]]::new()
foreach ($line in $newLines) {
    if ($line -match 'UpdateLayeredWindow\S*\s.*hashed=1\s.*full=(0x[0-9A-Fa-f]{16})') {
        $h = "0x" + $Matches[1].Substring(2).ToUpper()
        if (-not $hashes.Contains($h)) {
            $hashes.Add($h)
        }
    }
}

if ($hashes.Count -eq 0) {
    Write-Host ""
    Write-Host "No new OSD bitmap hashes were captured in '$HookLog'." -ForegroundColor Yellow
    Write-Host "Make sure the charger OSD actually appeared on screen, then re-run this script."
    exit 1
}

Write-Host ""
Write-Host "[3/3] Captured $($hashes.Count) unique full bitmap hash(es):" -ForegroundColor Green
$hashes | ForEach-Object { Write-Host "  $_" }

if ($DryRun) {
    Write-Host ""
    Write-Host "DryRun specified; osd_hashes.txt was left in mode=log."
    exit 0
}

$confirm = Read-Host "Write these hashes and enable mode=block in osd_hashes.txt? [Y/n]"
if ($confirm -match '^[Nn]') {
    Write-Host "Aborted. build\osd_hashes.txt remains in mode=log."
    exit 0
}

$blockContent = @"
# osd_hook.dll configuration (auto-reloaded when modified)
#
# Phase 1: Leave mode=log to capture bitmap hashes in:
#   %LOCALAPPDATA%\AsusBatteryNotiBlock\osd_hook.log
#
# Phase 2: Change to mode=block and list the Plugged-In / On-Battery
#   full= 64-bit hex hashes below (one per line).

mode=block

# Captured by capture_hashes.ps1
$($hashes -join "`r`n")
"@

Set-Content -Path $BuildHashes -Value $blockContent -Encoding ASCII
Set-Content -Path $SrcHashes   -Value $blockContent -Encoding ASCII

Write-Host ""
Write-Host "Updated:" -ForegroundColor Green
Write-Host "  $BuildHashes"
Write-Host "  $SrcHashes"
