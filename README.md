# ASUS Battery Notification Blocker

Silences **only** the ASUS charger plugged/unplugged and battery care mode notifications on Windows, while keeping all other system notifications working normally.

| Before | After |
| :---: | :---: |
| ![Before](gifs/2575820b-a73d-482b-b459-ab1250edd8d7.gif) | ![After](gifs/78b248a2-d419-49da-9f66-b508c85d356b.gif) |

## TLDR

* **Prereqs:** Windows 10/11, Administrator PowerShell, Python 3.10+ *(optional: VS 2022 `x86` C++ tools + `git`)* — [details](#prerequisites)

* **Install:** Clone/download the repo, open **Administrator PowerShell**, and paste:
  ```powershell
  $repo = @($PWD.Path, "$HOME\OneDrive\Documents\GitHub\asus_battery_noti_block", "$HOME\Documents\GitHub\asus_battery_noti_block", "$HOME\Desktop\asus_battery_noti_block", "$HOME\Downloads\asus_battery_noti_block", "$HOME\asus_battery_noti_block") | Where-Object { Test-Path "$_\install_all.ps1" } | Select-Object -First 1
  if (-not $repo) { $repo = (Read-Host "Paste the full path to your asus_battery_noti_block folder").Trim('"') }
  powershell -ExecutionPolicy Bypass -File "$repo\install_all.ps1"
  ```

  *(To undo later, see [Uninstall / Restore Defaults](#uninstall--restore-defaults).)*

* **Components:** OSD Blocker (`osd_blocker/`), Toast Forwarder (`toast_forwarder/`) — [details](#components)

* **Repo:** `install_all.ps1` / `uninstall_all.ps1` (optional: `build/osd_hashes.txt`); logs in `%LOCALAPPDATA%\AsusBatteryNotiBlock\` — [layout](#repository-layout)

---

## Components

On ASUS laptops, plugging or unplugging power triggers two UI systems:

1. **(Center-screen) ASUS On Screen Display Notification (`AsusOSD.exe` / `CNewOsd` / `ATKOSD2`):**
   * MyASUS's `AsusOptimization.exe` drives `AsusOSD.exe` (32-bit `x86`, Session 1) to draw a layered GDI+ popup.
   
   * **Solution (`osd_blocker/`):** A pure C++ `x86` MinHook DLL (`osd_hook.dll`) injected into `AsusOSD.exe` hashes the source bitmap passed to `UpdateLayeredWindow` and drops matching charger graphics **before a single frame is drawn (0-flash)**.

2. **(Bottom-right) Windows Toast Notification (`MyASUS` / `B9ECED6F ASUSPCAssistant_qmba6cd70vzyy!App`):**
   * MyASUS sends a `Battery Care Mode` Windows Toast 
      (`Tag=akh-bhc-acdc`, `launch="-HWSettingsToast acin_bkgnd"`).

   * Windows only provides an all-or-nothing notification switch per AppUserModelId (AUMID), and MyASUS provides no in-app toggle for this alert.

   * **Solution (`toast_forwarder/`):** Sets `ShowBanner=0` on MyASUS's AUMID so Windows never pops native MyASUS banners, while a Python startup watcher monitors `wpndatabase.db-wal`, drops `akh-bhc-acdc` / `Battery Care Mode` notifications, and forwards any other MyASUS alerts as normal Windows toasts.

---

## Prerequisites

* **Windows 10 / 11** (personally tested on Windows 11 with MyASUS & ASUS System Control Interface `asussci2`).
* **Administrator PowerShell** for Component A (`AsusOSD.exe` runs with elevated/system privileges).
* **Python 3.10+** (standard library only; no `pip install` needed) for Component B.
* *(Only if building C++ binaries from source)* **Visual Studio 2022** (or VS Build Tools) with **Desktop development with C++ (`x86` tools)** + `git` (to fetch MinHook).

---

## Repository Layout

### Root (All-in-One Scripts)
* **PowerShell scripts (`.ps1`)**
  * `install_all.ps1` — Runs the full setup for both Component A and Component B in one shot (**Administrator**).
  * `uninstall_all.ps1` — Removes both scheduled tasks, restores `ShowBanner=1`, and restarts `AsusOSD` / `ASUSOptimization` (**Administrator**).

### `osd_blocker/` (Component A — Center OSD Blocker)
* **PowerShell scripts (`.ps1`)**
  * `osd_blocker/capture_hashes.ps1` — Interactive **Administrator** script that captures charger OSD hashes and updates `osd_hashes.txt` to `mode=block`.
  * `osd_blocker/install_osd_task.ps1` — Registers or removes (`-Uninstall`) the `AsusBatteryNotiBlock_OSD` logon Scheduled Task (`RunLevel = Highest`).
* **Build script (`.bat`)**
  * `osd_blocker/build_x86.bat` — Clones MinHook into `third_party/minhook/` (if missing) and compiles `build/osd_hook.dll`, `build/osd_loader.exe`, and `build/osd_loader_bg.exe` with `/MT`.
* **C++ source (`.cpp`)**
  * `osd_blocker/osd_hook.cpp` — `x86` MinHook DLL (`UpdateLayeredWindow`, `UpdateLayeredWindowIndirect`, `ShowWindow`, `SetWindowPos`).
  * `osd_blocker/osd_loader.cpp` — `x86` process watcher/injector for `AsusOSD.exe`.
* **Config (`.txt`)**
  * `osd_blocker/osd_hashes.txt` — Template/backup config (`mode=log` or `mode=block` + 64-bit hex hashes).

### `toast_forwarder/` (Component B — MyASUS Toast Silencer)
* **PowerShell scripts (`.ps1`)**
  * `toast_forwarder/toast_setup.ps1` — Sets `ShowBanner=0` on MyASUS, registers the Start Menu AUMID shortcut (`AsusBatteryNotiBlock.MyAsusForwarder`), and optionally installs the logon task (`-InstallTask`).
  * `toast_forwarder/toast_restore.ps1` — Restores `ShowBanner=1` and optionally removes the Scheduled Task and shortcut (`-RemoveTask`).
* **Python script (`.py`)**
  * `toast_forwarder/toast_forwarder.py` — Watches `wpndatabase.db-wal`, suppresses `akh-bhc-acdc` / `acin_bkgnd`, and forwards all other MyASUS toasts.

### `build/` (Compiled Binaries & Active Runtime Config)
* **Binaries (`.dll`, `.exe`)**
  * `build/osd_hook.dll` — Compiled `x86` hook DLL injected into `AsusOSD.exe`.
  * `build/osd_loader.exe` — Interactive console injector (used during hash capture/testing).
  * `build/osd_loader_bg.exe` — Windowless background injector (used by Task Scheduler at logon).
* **Active config (`.txt`)**
  * `build/osd_hashes.txt` — Live config read and hot-reloaded (~1s) by `build/osd_hook.dll`.

### `/` Files You Directly Interact With

Most files in the repository are internals you never need to open or edit. During normal setup, you only interact with:

* **Scripts you run:**
  * `install_all.ps1` — **Easiest option:** runs the entire install & task setup in one command.
  * `uninstall_all.ps1` — **Easiest undo:** cleanly removes everything and restores defaults in one command.
  * *(Or run individually:)* `osd_blocker/capture_hashes.ps1`, `osd_blocker/install_osd_task.ps1`, `toast_forwarder/toast_setup.ps1`, `toast_forwarder/toast_forwarder.py --test`, `toast_forwarder/toast_restore.ps1`.
* **Files you MIGHT edit:**
  * `build/osd_hashes.txt` — Automatically populated by `capture_hashes.ps1`; you only edit this by hand if you want to manually toggle `mode=log`/`mode=block` or add/remove `full=0x...` hashes.
* **Internals (no need to touch):**
  * `osd_blocker/*.cpp`, `osd_blocker/build_x86.bat`, `build/*.dll`, `build/*.exe`, and `third_party/minhook/` only matter if you choose to modify or recompile the C++ code yourself.

> **NOTE ON LOGS:** All runtime logs are written to `%LOCALAPPDATA%\AsusBatteryNotiBlock\` (`C:\Users\<username>\AppData\Local\AsusBatteryNotiBlock\`), including `osd_hook.log`, `osd_loader.log`, and `toast_forwarder.log`.

---

## Install/Setup Instructions

> **PowerShell Path & Execution Policy Note:** Administrator PowerShell opens in `C:\Windows\system32` by default, so relative `.\` paths only work after you `cd` into where this folder is saved on your machine (for example, `cd <C:\Users\mackbroks\OneDrive\Documents\GitHub\asus_battery_noti_block>`). 

### C:\Users\<user>\Downloads\asus_battery_noti_block

### The **All-in-One** install instructions below locate your folder automatically (no `cd` or `.\` needed) and use `-ExecutionPolicy Bypass` so Windows's default policies won't block them.

---

### All-in-One Install

Open **Administrator PowerShell** and paste this entire block:

```powershell
$repo = @($PWD.Path, "$HOME\OneDrive\Documents\GitHub\asus_battery_noti_block", "$HOME\Documents\GitHub\asus_battery_noti_block", "$HOME\Desktop\asus_battery_noti_block", "$HOME\Downloads\asus_battery_noti_block", "$HOME\asus_battery_noti_block") | Where-Object { Test-Path "$_\install_all.ps1" } | Select-Object -First 1
if (-not $repo) { $repo = (Read-Host "Paste the full path to your asus_battery_noti_block folder").Trim('"') }
powershell -ExecutionPolicy Bypass -File "$repo\install_all.ps1"
```

This single command builds binaries if missing, walks you through capturing your laptop's charger OSD hashes, installs and starts both logon tasks, and pops a test toast for Component B.

---

### Manual Install (Not Recommended)

If you prefer to run individual scripts yourself, first `cd` into where you saved this folder (adjust the path if yours is elsewhere):

```powershell
cd "$HOME\OneDrive\Documents\GitHub\asus_battery_noti_block"
```

#### Optional: Build C++ binaries from source

Pre-built `x86` binaries live in `build/`. To rebuild from source (or if `build/` is empty):

```powershell
git clone https://github.com/<your-username>/asus_battery_noti_block.git
cd asus_battery_noti_block
.\osd_blocker\build_x86.bat
```

(`build_x86.bat` automatically clones [MinHook](https://github.com/TsudaKageyu/minhook) into `third_party\minhook` if it isn't present.)

---

### Component A: Silence the Charger On Screen Display

> **Must be run in an Administrator PowerShell**

#### 1. Capture your laptop's charger OSD bitmap hashes (automated)

Different Windows DPI scaling settings (100%, 125%, 150%) or ASUS models produce different bitmap pixel hashes. Run the automated capture script and follow the prompts:

```powershell
powershell -ExecutionPolicy Bypass -File ".\osd_blocker\capture_hashes.ps1"
```

What this does:
1. Temporarily switches `build\osd_hashes.txt` to `mode=log`.
2. Injects `build\osd_hook.dll` into the running `AsusOSD.exe`.
3. Prompts you to unplug/re-plug your charger once without pressing other hotkeys.
4. Parses the new `full=0x...` hashes from `%LOCALAPPDATA%\AsusBatteryNotiBlock\osd_hook.log` and writes them into `build\osd_hashes.txt` and `osd_blocker\osd_hashes.txt` with `mode=block`.

#### 2. Install auto-start at login

Still in **Administrator PowerShell**:

```powershell
powershell -ExecutionPolicy Bypass -File ".\osd_blocker\install_osd_task.ps1"
Start-ScheduledTask -TaskName "AsusBatteryNotiBlock_OSD"
```

---

### Component B: Silence the MyASUS Battery Toast (Bottom-Right Notification)

> Can be run in a **standard (non-admin) PowerShell** or **Administrator Powershell** window.

#### 1. Configure default notification banner settings (`ShowBanner=0`), register the forwarder AUMID, and install auto-start

```powershell
powershell -ExecutionPolicy Bypass -File ".\toast_forwarder\toast_setup.ps1" -InstallTask
```

#### 2. Test forwarded toast rendering and start the background watcher

```powershell
python ".\toast_forwarder\toast_forwarder.py" --test
Start-ScheduledTask -TaskName "AsusBatteryNotiBlock_ToastForwarder"
```

* `--test` pops a sample toast from `MyASUS Toast Forwarder` so you can confirm forwarded non-battery notifications appear normally.
* Charger plug/unplug events (`Tag=akh-bhc-acdc`) are logged as `SUPPRESSED` in `%LOCALAPPDATA%\AsusBatteryNotiBlock\toast_forwarder.log` and produce **0 visual banner flash**.

---

## Troubleshooting & Logs

* **Logs location:** `%LOCALAPPDATA%\AsusBatteryNotiBlock\`
  * `osd_loader.log` — Injection status (`Access denied` means `osd_loader` wasn't run elevated).
  * `osd_hook.log` — Captured `full=0x...` hashes (in `mode=log`) or `BLOCKED` entries (in `mode=block`).
  * `toast_forwarder.log` — `SUPPRESSED` battery toasts and `FORWARDING` non-battery MyASUS toasts.

* **Rebuilding `osd_hook.dll` while loaded:** Because `AsusOSD.exe` locks `build\osd_hook.dll` once injected, restart `ASUS Optimization` (or reboot) before re-running `osd_blocker\build_x86.bat`.
* **Manual hash editing:** Only add **`full=0x...`** hashes to `osd_hashes.txt`. Do **not** add `mask=0x...` hashes—the rounded OSD box silhouette (`mask`) is shared across all `AsusOSD` icons.

---

## Uninstall / Restore Defaults

### All-in-One Uninstall

Open **Administrator PowerShell** and paste this block (finds your folder automatically, removes both scheduled tasks, restores `ShowBanner=1`, and restarts `AsusOSD` / `ASUSOptimization`):

```powershell
$repo = @($PWD.Path, "$HOME\OneDrive\Documents\GitHub\asus_battery_noti_block", "$HOME\Documents\GitHub\asus_battery_noti_block", "$HOME\Desktop\asus_battery_noti_block", "$HOME\Downloads\asus_battery_noti_block", "$HOME\asus_battery_noti_block") | Where-Object { Test-Path "$_\uninstall_all.ps1" } | Select-Object -First 1
if (-not $repo) { $repo = (Read-Host "Paste the full path to your asus_battery_noti_block folder").Trim('"') }
powershell -ExecutionPolicy Bypass -File "$repo\uninstall_all.ps1"
```

### Manual Uninstall (from inside your repo folder) (Not Recommended)

```powershell
powershell -ExecutionPolicy Bypass -File ".\osd_blocker\install_osd_task.ps1" -Uninstall
powershell -ExecutionPolicy Bypass -File ".\toast_forwarder\toast_restore.ps1" -RemoveTask
Stop-Process -Name "AsusOSD" -Force -ErrorAction SilentlyContinue
Restart-Service -Name "ASUSOptimization" -Force
```