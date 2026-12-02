#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdarg.h>
#include <wchar.h>

#include <string>
#include <vector>

namespace {

std::wstring g_logPath;
bool g_consoleMode = false;

std::wstring GetLocalAppDataDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        return std::wstring(buf);
    }
    return L"C:\\Windows\\Temp";
}

void WriteLog(const char* fmt, ...) {
    char msg[1024]{};
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);

    SYSTEMTIME st{};
    GetLocalTime(&st);

    if (g_consoleMode) {
        printf("%02u:%02u:%02u.%03u | %s\n",
               st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, msg);
    }

    if (!g_logPath.empty()) {
        FILE* fp = nullptr;
        if (_wfopen_s(&fp, g_logPath.c_str(), L"a") == 0 && fp) {
            fprintf(fp, "%04u-%02u-%02u %02u:%02u:%02u.%03u | %s\n",
                    st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                    st.wMilliseconds, msg);
            fclose(fp);
        }
    }
}

bool EnableDebugPrivilege() {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken)) {
        return false;
    }

    LUID luid{};
    bool ok = false;
    if (LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &luid)) {
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = luid;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        ok = AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(tp), nullptr, nullptr) &&
             (GetLastError() == ERROR_SUCCESS);
    }
    CloseHandle(hToken);
    return ok;
}

std::vector<DWORD> FindProcessIdsByName(const wchar_t* targetExe) {
    std::vector<DWORD> pids;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return pids;

    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, targetExe) == 0) {
                pids.push_back(pe.th32ProcessID);
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pids;
}

bool IsDllLoadedInProcess(DWORD pid, const wchar_t* dllPath) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
    if (snap == INVALID_HANDLE_VALUE) {
        return false;
    }

    const wchar_t* baseName = wcsrchr(dllPath, L'\\');
    baseName = baseName ? (baseName + 1) : dllPath;

    bool found = false;
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    if (Module32FirstW(snap, &me)) {
        do {
            if (_wcsicmp(me.szExePath, dllPath) == 0 || _wcsicmp(me.szModule, baseName) == 0) {
                found = true;
                break;
            }
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    return found;
}

bool InjectDll(DWORD pid, const wchar_t* dllPath) {
    HANDLE hProc = OpenProcess(
        PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
        FALSE, pid);
    if (!hProc) {
        WriteLog("OpenProcess failed for PID=%lu (err=%lu). Run elevated if AsusOSD is elevated.",
                 pid, GetLastError());
        return false;
    }

    // Verify bitness matches this 32-bit loader/DLL
    BOOL isWow64 = FALSE;
    typedef BOOL(WINAPI* PFN_IsWow64Process)(HANDLE, PBOOL);
    auto fnWow64 = reinterpret_cast<PFN_IsWow64Process>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "IsWow64Process"));
    if (fnWow64 && fnWow64(hProc, &isWow64)) {
        BOOL selfWow64 = FALSE;
        fnWow64(GetCurrentProcess(), &selfWow64);
        if (isWow64 != selfWow64) {
            WriteLog("Bitness mismatch for PID=%lu (targetWow64=%d, selfWow64=%d).",
                     pid, isWow64, selfWow64);
            CloseHandle(hProc);
            return false;
        }
    }

    size_t bytes = (wcslen(dllPath) + 1) * sizeof(wchar_t);
    LPVOID remoteMem = VirtualAllocEx(hProc, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remoteMem) {
        WriteLog("VirtualAllocEx failed for PID=%lu (err=%lu).", pid, GetLastError());
        CloseHandle(hProc);
        return false;
    }

    if (!WriteProcessMemory(hProc, remoteMem, dllPath, bytes, nullptr)) {
        WriteLog("WriteProcessMemory failed for PID=%lu (err=%lu).", pid, GetLastError());
        VirtualFreeEx(hProc, remoteMem, 0, MEM_RELEASE);
        CloseHandle(hProc);
        return false;
    }

    LPTHREAD_START_ROUTINE loadLibW = reinterpret_cast<LPTHREAD_START_ROUTINE>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "LoadLibraryW"));

    HANDLE hThread = CreateRemoteThread(hProc, nullptr, 0, loadLibW, remoteMem, 0, nullptr);
    if (!hThread) {
        WriteLog("CreateRemoteThread failed for PID=%lu (err=%lu).", pid, GetLastError());
        VirtualFreeEx(hProc, remoteMem, 0, MEM_RELEASE);
        CloseHandle(hProc);
        return false;
    }

    WaitForSingleObject(hThread, 5000);
    DWORD exitCode = 0;
    GetExitCodeThread(hThread, &exitCode);

    CloseHandle(hThread);
    VirtualFreeEx(hProc, remoteMem, 0, MEM_RELEASE);
    CloseHandle(hProc);

    if (exitCode == 0) {
        WriteLog("Remote LoadLibraryW returned NULL in PID=%lu.", pid);
        return false;
    }

    // Successfully injected
    WriteLog("Injected osd_hook.dll into AsusOSD.exe PID=%lu (HMODULE=0x%lX).", pid, exitCode);
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    bool runOnce = false;
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"--once") == 0) runOnce = true;
        if (_wcsicmp(argv[i], L"--console") == 0) g_consoleMode = true;
    }
    if (GetConsoleWindow() != nullptr) {
        g_consoleMode = true;
    }

    HANDLE hMutex = CreateMutexW(nullptr, FALSE, L"Local\\AsusOsdHookLoaderMutex");
    if (hMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        WriteLog("Another instance of osd_loader.exe is already running. Exiting.");
        CloseHandle(hMutex);
        return 0;
    }

    std::wstring appDir = GetLocalAppDataDir() + L"\\AsusBatteryNotiBlock";
    CreateDirectoryW(appDir.c_str(), nullptr);
    g_logPath = appDir + L"\\osd_loader.log";

    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring dllPath(exePath);
    size_t slash = dllPath.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        dllPath = dllPath.substr(0, slash + 1) + L"osd_hook.dll";
    } else {
        dllPath = L"osd_hook.dll";
    }

    if (GetFileAttributesW(dllPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        WriteLog("Missing DLL next to loader: %ls", dllPath.c_str());
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    bool priv = EnableDebugPrivilege();
    WriteLog("osd_loader started (SeDebugPrivilege=%s). Watching AsusOSD.exe...",
             priv ? "enabled" : "not-held");

    while (true) {
        std::vector<DWORD> pids = FindProcessIdsByName(L"AsusOSD.exe");
        for (DWORD pid : pids) {
            if (!IsDllLoadedInProcess(pid, dllPath.c_str())) {
                InjectDll(pid, dllPath.c_str());
            }
        }
        if (runOnce) break;
        Sleep(1000);
    }

    if (hMutex) CloseHandle(hMutex);
    return 0;
}
