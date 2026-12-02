param(
    [switch]$RemoveTask
)

$ErrorActionPreference = "Stop"

$TargetAumid = "B9ECED6F.ASUSPCAssistant_qmba6cd70vzyy!App"
$RegPath = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Notifications\Settings\$TargetAumid"

if (Test-Path $RegPath) {
    New-ItemProperty -Path $RegPath -Name "ShowBanner" -Value 1 -PropertyType DWord -Force | Out-Null
    Write-Host "Restored ShowBanner=1 for $TargetAumid"
}

if ($RemoveTask) {
    $TaskName = "AsusBatteryNotiBlock_ToastForwarder"
    if (Get-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue) {
        Stop-ScheduledTask -TaskName $TaskName -ErrorAction SilentlyContinue
        Unregister-ScheduledTask -TaskName $TaskName -Confirm:$false
        Write-Host "Removed scheduled task '$TaskName'."
    }
    $ShortcutPath = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs\MyASUS Toast Forwarder.lnk"
    if (Test-Path $ShortcutPath) {
        Remove-Item $ShortcutPath -Force
        Write-Host "Removed shortcut '$ShortcutPath'."
    }
}
