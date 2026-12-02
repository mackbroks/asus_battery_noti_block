$ErrorActionPreference = "Stop"

# Verify Administrator privileges
$identity  = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host "ERROR: uninstall_all.ps1 must be run from an Administrator PowerShell window." -ForegroundColor Red
    Write-Host "Right-click Start -> Terminal (Admin) / PowerShell (Admin), then run:"
    Write-Host "  powershell -ExecutionPolicy Bypass -File `"$PSCommandPath`""
    exit 1
}

$Root       = $PSScriptRoot
$InstallOsd = Join-Path $Root "osd_blocker\install_osd_task.ps1"
$RestorePs1 = Join-Path $Root "toast_forwarder\toast_restore.ps1"

Write-Host "= ASUS Battery Notification Blocker - Full Uninstall" -ForegroundColor Cyan

Write-Host ""
Write-Host "[1/3] Removing Component A (OSD blocker task)..." -ForegroundColor Cyan
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $InstallOsd -Uninstall
Stop-Process -Name "osd_loader", "osd_loader_bg" -Force -ErrorAction SilentlyContinue

Write-Host ""
Write-Host "[2/3] Removing Component B (Toast forwarder task & restoring ShowBanner=1)..." -ForegroundColor Cyan
& powershell.exe -NoProfile -ExecutionPolicy Bypass -File $RestorePs1 -RemoveTask

Write-Host ""
Write-Host "[3/3] Restarting AsusOSD and ASUSOptimization to unload osd_hook.dll..." -ForegroundColor Cyan
Stop-Process -Name "AsusOSD" -Force -ErrorAction SilentlyContinue
Restart-Service -Name "ASUSOptimization" -Force -ErrorAction SilentlyContinue

Write-Host ""
Write-Host "= Defaults Restored" -ForegroundColor Green
Write-Host "Scheduled tasks removed, ShowBanner=1 restored for MyASUS, and osd_hook.dll unloaded."
