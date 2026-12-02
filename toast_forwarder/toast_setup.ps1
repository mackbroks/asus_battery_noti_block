param(
    [switch]$InstallTask
)

$ErrorActionPreference = "Stop"

$TargetAumid = "B9ECED6F.ASUSPCAssistant_qmba6cd70vzyy!App"
$ForwarderAumid = "AsusBatteryNotiBlock.MyAsusForwarder"
$RegPath = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Notifications\Settings\$TargetAumid"

# 1. Disable native MyASUS banner popups (0-flash) while keeping delivery + Action Center active
if (-not (Test-Path $RegPath)) {
    New-Item -Path $RegPath -Force | Out-Null
}
New-ItemProperty -Path $RegPath -Name "Enabled" -Value 1 -PropertyType DWord -Force | Out-Null
New-ItemProperty -Path $RegPath -Name "ShowInActionCenter" -Value 1 -PropertyType DWord -Force | Out-Null
New-ItemProperty -Path $RegPath -Name "ShowBanner" -Value 0 -PropertyType DWord -Force | Out-Null

Write-Host "Configured Registry for $TargetAumid : Enabled=1, ShowInActionCenter=1, ShowBanner=0"

# 2. Register a Start Menu shortcut with a clean AppUserModelId for forwarded toasts
$PythonW = (Get-Command pythonw.exe -ErrorAction SilentlyContinue).Source
if (-not $PythonW) {
    $py = (Get-Command python.exe -ErrorAction Stop).Source
    $PythonW = Join-Path (Split-Path $py) "pythonw.exe"
}
$ScriptPath = Join-Path $PSScriptRoot "toast_forwarder.py"
$ShortcutPath = Join-Path $env:APPDATA "Microsoft\Windows\Start Menu\Programs\MyASUS Toast Forwarder.lnk"

Add-Type @"
using System;
using System.Runtime.InteropServices;
using System.Runtime.InteropServices.ComTypes;

public static class ShortcutHelper {
    [ComImport, Guid("00021401-0000-0000-C000-000000000046")]
    private class CShellLink {}

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("000214F9-0000-0000-C000-000000000046")]
    private interface IShellLinkW {
        void GetPath([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszFile, int cchMaxPath, IntPtr pfd, int fFlags);
        void GetIDList(out IntPtr ppidl);
        void SetIDList(IntPtr pidl);
        void GetDescription([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszName, int cchMaxName);
        void SetDescription([MarshalAs(UnmanagedType.LPWStr)] string pszName);
        void GetWorkingDirectory([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszDir, int cchMaxPath);
        void SetWorkingDirectory([MarshalAs(UnmanagedType.LPWStr)] string pszDir);
        void GetArguments([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszArgs, int cchMaxPath);
        void SetArguments([MarshalAs(UnmanagedType.LPWStr)] string pszArgs);
        void GetHotkey(out short pwHotkey);
        void SetHotkey(short wHotkey);
        void GetShowCmd(out int piShowCmd);
        void SetShowCmd(int iShowCmd);
        void GetIconLocation([Out, MarshalAs(UnmanagedType.LPWStr)] System.Text.StringBuilder pszIconPath, int cchIconPath, out int piIcon);
        void SetIconLocation([MarshalAs(UnmanagedType.LPWStr)] string pszIconPath, int iIcon);
        void SetRelativePath([MarshalAs(UnmanagedType.LPWStr)] string pszPathRel, int dwReserved);
        void Resolve(IntPtr hwnd, int fFlags);
        void SetPath([MarshalAs(UnmanagedType.LPWStr)] string pszFile);
    }

    [ComImport, InterfaceType(ComInterfaceType.InterfaceIsIUnknown), Guid("886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99")]
    private interface IPropertyStore {
        void GetCount(out uint cProps);
        void GetAt(uint iProp, out PROPERTYKEY pkey);
        void GetValue(ref PROPERTYKEY key, out PROPVARIANT pv);
        void SetValue(ref PROPERTYKEY key, ref PROPVARIANT pv);
        void Commit();
    }

    [StructLayout(LayoutKind.Sequential, Pack = 4)]
    private struct PROPERTYKEY {
        public Guid fmtid;
        public uint pid;
    }

    [StructLayout(LayoutKind.Explicit)]
    private struct PROPVARIANT {
        [FieldOffset(0)] public ushort vt;
        [FieldOffset(8)] public IntPtr pwszVal;
    }

    [DllImport("ole32.dll")]
    private static extern int PropVariantClear(ref PROPVARIANT pvar);

    public static void CreateShortcut(string lnkPath, string exePath, string args, string workDir, string aumid) {
        var link = (IShellLinkW)new CShellLink();
        link.SetPath(exePath);
        link.SetArguments(args);
        link.SetWorkingDirectory(workDir);

        var store = (IPropertyStore)link;
        var key = new PROPERTYKEY {
            fmtid = new Guid("9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3"),
            pid = 5 // System.AppUserModel.ID
        };
        var pv = new PROPVARIANT {
            vt = 31, // VT_LPWSTR
            pwszVal = Marshal.StringToCoTaskMemUni(aumid)
        };
        store.SetValue(ref key, ref pv);
        store.Commit();
        PropVariantClear(ref pv);

        var file = (IPersistFile)link;
        file.Save(lnkPath, true);
    }
}
"@

[ShortcutHelper]::CreateShortcut($ShortcutPath, $PythonW, "`"$ScriptPath`"", $PSScriptRoot, $ForwarderAumid)
Write-Host "Registered Start Menu AUMID shortcut: $ShortcutPath ($ForwarderAumid)"

if ($InstallTask) {
    $TaskName = "AsusBatteryNotiBlock_ToastForwarder"
    $principal = New-ScheduledTaskPrincipal -UserId $env:USERNAME -LogonType Interactive -RunLevel Limited
    $trigger   = New-ScheduledTaskTrigger -AtLogOn -User $env:USERNAME
    $action    = New-ScheduledTaskAction -Execute $PythonW -Argument "`"$ScriptPath`"" -WorkingDirectory $PSScriptRoot
    $settings  = New-ScheduledTaskSettingsSet `
        -AllowStartIfOnBatteries `
        -DontStopIfGoingOnBatteries `
        -ExecutionTimeLimit ([TimeSpan]::Zero) `
        -MultipleInstances IgnoreNew

    Register-ScheduledTask -TaskName $TaskName -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Force | Out-Null
    Write-Host "Installed scheduled task '$TaskName' -> $PythonW `"$ScriptPath`"" -ForegroundColor Green
}
