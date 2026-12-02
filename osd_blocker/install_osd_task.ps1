param(
    [switch]$Uninstall
)

$ErrorActionPreference = "Stop"

$identity  = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host "ERROR: install_osd_task.ps1 must be run from an Administrator PowerShell window." -ForegroundColor Red
    Write-Host "Right-click PowerShell -> 'Run as administrator', then run:"
    Write-Host "  powershell -ExecutionPolicy Bypass -File `"$PSCommandPath`""
    exit 1
}

$TaskName = "AsusBatteryNotiBlock_OSD"
$Root = Split-Path -Parent $PSScriptRoot
$LoaderExe = Join-Path $Root "build\osd_loader_bg.exe"

if ($Uninstall) {
    if (Get-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue) {
        Stop-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue
        Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false
        Write-Host "Removed scheduled task '$TaskName'."
    } else {
        Write-Host "Scheduled task '$TaskName' is not installed."
    }
    exit 0
}

if (-not (Test-Path $LoaderExe)) {
    throw "Built loader not found at '$LoaderExe'. Run osd_blocker\build_x86.bat first."
}

$principal = New-ScheduledTaskPrincipal -UserId $env:USERNAME -LogonType Interactive -RunLevel Highest
$trigger   = New-ScheduledTaskTrigger -AtLogOn -User $env:USERNAME
$action    = New-ScheduledTaskAction -Execute $LoaderExe -WorkingDirectory (Split-Path $LoaderExe)
$settings  = New-ScheduledTaskSettingsSet `
    -AllowStartIfOnBatteries `
    -DontStopIfGoingOnBatteries `
    -ExecutionTimeLimit ([TimeSpan]::Zero) `
    -MultipleInstances IgnoreNew

Register-ScheduledTask -TaskName $TaskName -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Force | Out-Null
Write-Host "Installed scheduled task '$TaskName' -> $LoaderExe (RunLevel=Highest)." -ForegroundColor Green
