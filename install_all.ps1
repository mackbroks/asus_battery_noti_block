param(
    [switch]$SkipCapture
)

$ErrorActionPreference = "Stop"

# Verify Administrator privileges
$identity  = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host "ERROR: install_all.ps1 must be run from an Administrator PowerShell window." -ForegroundColor Red
    Write-Host "Right-click Start -> Terminal (Admin) / PowerShell (Admin), then run:"
    Write-Host "  powershell -ExecutionPolicy Bypass -File `"$PSCommandPath`""
    exit 1
}

$Root = $PSScriptRoot
$BuildDll     = Join-Path $Root "build\osd_hook.dll"
$BuildLoader  = Join-Path $Root "build\osd_loader_bg.exe"
$BuildBat     = Join-Path $Root "osd_blocker\build_x86.bat"
$CapturePs1   = Join-Path $Root "osd_blocker\capture_hashes.ps1"
$InstallOsd   = Join-Path $Root "osd_blocker\install_osd_task.ps1"
$BuildHashes  = Join-Path $Root "build\osd_hashes.txt"
$ToastSetup   = Join-Path $Root "toast_forwarder\toast_setup.ps1"
$ToastPy      = Join-Path $Root "toast_forwarder\toast_forwarder.py"

Write-Host "=== ASUS Battery Notification Blocker - Full Install ===" -ForegroundColor Cyan
Write-Host "Repo root: $Root"

# 1. Build x86 binaries if missing
if (-not (Test-Path $BuildDll) -or -not (Test-Path $BuildLoader)) {
    Write-Host ""
    Write-Host "[Step 1/5] Pre-built binaries missing; building from source..." -ForegroundColor Cyan
    & cmd.exe /c "`"$BuildBat`""
    if ($LASTEXITCODE -ne 0) {
        throw "build_x86.bat failed with exit code $LASTEXITCODE."
    }
} else {
    Write-Host ""
    Write-Host "[Step 1/5] Using existing binaries in build\" -ForegroundColor Green
}

# 2. Capture charger OSD hashes (unless -SkipCapture or user keeps existing block hashes)
$runCapture = -not $SkipCapture
if ($runCapture -and (Test-Path $BuildHashes)) {
    $hashText = Get-Content $BuildHashes -Raw
    if ($hashText -match '(?m)^mode=block\s*$' -and $hashText -match '(?m)^0x[0-9A-Fa-f]{16}\s*$') {
        $ans = Read-Host "`nbuild\osd_hashes.txt already has blocked hashes. Re-capture hashes for this PC? [Y/n]"
        if ($ans -match '^[Nn]') {
            $runCapture = $false
        }
    }
}

if ($runCapture) {
    Write-Host ""
    Write-Host "[Step 2/5] Capturing charger OSD bitmap hashes..." -ForegroundColor Cyan
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $CapturePs1
    if ($LASTEXITCODE -ne 0) {
        throw "capture_hashes.ps1 failed with exit code $LASTEXITCODE."
    }
} else {
    Write-Host ""
    Write-Host "[Step 2/5] Keeping existing osd_hashes.txt configuration." -ForegroundColor Green
}

# 3. Install and start Component A (OSD blocker logon task)
Write-Host ""
Write-Host "[Step 3/5] Installing and starting Component A (OSD blocker)..." -ForegroundColor Cyan
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $InstallOsd
if ($LASTEXITCODE -ne 0) {
    throw "install_osd_task.ps1 failed with exit code $LASTEXITCODE."
}
Start-ScheduledTask -TaskName "AsusBatteryNotiBlock_OSD"

# 4. Configure and install Component B (Toast silencer + forwarder logon task)
Write-Host ""
Write-Host "[Step 4/5] Configuring Component B (MyASUS ShowBanner=0 + Toast Forwarder)..." -ForegroundColor Cyan
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $ToastSetup -InstallTask
if ($LASTEXITCODE -ne 0) {
    throw "toast_setup.ps1 failed with exit code $LASTEXITCODE."
}

# 5. Test and start Component B background watcher
Write-Host ""
Write-Host "[Step 5/5] Testing Toast Forwarder and starting background task..." -ForegroundColor Cyan
$py = (Get-Command python.exe -ErrorAction SilentlyContinue).Source
if ($py) {
    & $py $ToastPy --test
} else {
    Write-Host "WARNING: python.exe not found on PATH; skipping --test toast." -ForegroundColor Yellow
}
Start-ScheduledTask -TaskName "AsusBatteryNotiBlock_ToastForwarder"

Write-Host ""
Write-Host "= Installation Complete" -ForegroundColor Green
Write-Host "Both components are active now and scheduled to run automatically at login."
Write-Host "Logs: $env:LOCALAPPDATA\AsusBatteryNotiBlock\"
Write-Host "To uninstall later: powershell -ExecutionPolicy Bypass -File `"$(Join-Path $Root 'uninstall_all.ps1')`""
