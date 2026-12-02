#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <wchar.h>

#include <atomic>
#include <string>
#include <vector>

#include "MinHook.h"

namespace {

HMODULE g_selfModule = nullptr;
std::wstring g_configPath;
std::wstring g_logPath;

CRITICAL_SECTION g_stateLock;
bool g_lockInit = false;

enum class HookMode {
    LogOnly = 0,
    BlockMatches = 1
};

HookMode g_mode = HookMode::LogOnly;
std::vector<uint64_t> g_blockedHashes;
FILETIME g_lastConfigWrite{};
bool g_hasConfigWrite = false;
DWORD g_lastConfigCheckTick = 0;

// Tracks whether the current CNewOsd display burst was suppressed so
// follow-up ShowWindow / fade-frame calls for the same burst are also dropped,
// and whether AsusOSD logically considers the window already visible.
bool g_suppressActive = false;
bool g_logicallyVisible = false;

using PFN_UpdateLayeredWindow = BOOL(WINAPI*)(
    HWND, HDC, POINT*, SIZE*, HDC, POINT*, COLORREF, BLENDFUNCTION*, DWORD);
using PFN_UpdateLayeredWindowIndirect = BOOL(WINAPI*)(
    HWND, const UPDATELAYEREDWINDOWINFO*);
using PFN_ShowWindow = BOOL(WINAPI*)(HWND, int);
using PFN_SetWindowPos = BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT);

PFN_UpdateLayeredWindow g_origULW = nullptr;
PFN_UpdateLayeredWindowIndirect g_origULWI = nullptr;
PFN_ShowWindow g_origShowWindow = nullptr;
PFN_SetWindowPos g_origSetWindowPos = nullptr;

std::wstring GetLocalAppDataDir() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        return std::wstring(buf);
    }
    return L"C:\\Windows\\Temp";
}

void EnsureDirExists(const std::wstring& dir) {
    CreateDirectoryW(dir.c_str(), nullptr);
}

void WriteLog(const char* fmt, ...) {
    if (g_logPath.empty()) return;
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, g_logPath.c_str(), L"a") != 0 || !fp) {
        return;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);
    fprintf(fp, "%04u-%02u-%02u %02u:%02u:%02u.%03u [tid=%lu] ",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            st.wMilliseconds, GetCurrentThreadId());

    va_list args;
    va_start(args, fmt);
    vfprintf(fp, fmt, args);
    va_end(args);

    fprintf(fp, "\n");
    fclose(fp);
}

bool IsTargetOsdWindow(HWND hWnd) {
    if (!hWnd) return false;
    wchar_t cls[64]{};
    if (GetClassNameW(hWnd, cls, 64) <= 0) return false;
    return wcscmp(cls, L"CNewOsd") == 0;
}

uint64_t Fnv1a64(const uint8_t* data, size_t len) {
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        hash ^= data[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

bool HashLayeredSource(HDC hdcSrc, int srcX, int srcY, int width, int height,
                       uint64_t* outFullHash, uint64_t* outMaskHash) {
    if (!hdcSrc || width <= 0 || height <= 0) return false;
    if (width > 4096 || height > 4096) return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height; // top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC memDc = CreateCompatibleDC(hdcSrc);
    if (!memDc) return false;

    HBITMAP dib = CreateDIBSection(memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        DeleteDC(memDc);
        return false;
    }

    HGDIOBJ oldBmp = SelectObject(memDc, dib);
    BOOL copied = BitBlt(memDc, 0, 0, width, height, hdcSrc, srcX, srcY, SRCCOPY);
    GdiFlush();

    bool ok = false;
    if (copied) {
        size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
        size_t byteCount = pixelCount * 4;
        const uint8_t* px = static_cast<const uint8_t*>(bits);

        if (outFullHash) {
            *outFullHash = Fnv1a64(px, byteCount);
        }
        if (outMaskHash) {
            // Alpha-occupancy hash: useful if alpha values scale during fade-in.
            uint64_t mhash = 14695981039346656037ULL;
            for (size_t i = 0; i < pixelCount; ++i) {
                uint8_t a = px[i * 4 + 3];
                uint8_t nonzero = (a > 8) ? 1 : 0;
                mhash ^= nonzero;
                mhash *= 1099511628211ULL;
            }
            *outMaskHash = mhash;
        }
        ok = true;
    }

    SelectObject(memDc, oldBmp);
    DeleteObject(dib);
    DeleteDC(memDc);
    return ok;
}

void ReloadConfigIfNeeded(bool force) {
    DWORD now = GetTickCount();
    if (!force && (now - g_lastConfigCheckTick) < 1000) {
        return;
    }
    g_lastConfigCheckTick = now;

    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(g_configPath.c_str(), GetFileExInfoStandard, &fad)) {
        return;
    }
    if (!force && g_hasConfigWrite &&
        CompareFileTime(&fad.ftLastWriteTime, &g_lastConfigWrite) == 0) {
        return;
    }
    g_lastConfigWrite = fad.ftLastWriteTime;
    g_hasConfigWrite = true;

    FILE* fp = nullptr;
    if (_wfopen_s(&fp, g_configPath.c_str(), L"r") != 0 || !fp) {
        return;
    }

    HookMode newMode = HookMode::LogOnly;
    std::vector<uint64_t> newHashes;

    char line[512]{};
    while (fgets(line, sizeof(line), fp)) {
        // Trim whitespace
        char* p = line;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
        size_t len = strlen(p);
        while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t' ||
                           p[len - 1] == '\r' || p[len - 1] == '\n')) {
            p[--len] = '\0';
        }
        if (len == 0 || p[0] == '#') continue;

        if (_stricmp(p, "mode=block") == 0) {
            newMode = HookMode::BlockMatches;
        } else if (_stricmp(p, "mode=log") == 0) {
            newMode = HookMode::LogOnly;
        } else if (_strnicmp(p, "0x", 2) == 0) {
            char* endPtr = nullptr;
            uint64_t val = _strtoui64(p, &endPtr, 16);
            if (endPtr != p) {
                newHashes.push_back(val);
            }
        }
    }
    fclose(fp);

    g_mode = newMode;
    g_blockedHashes = std::move(newHashes);
    WriteLog("Config loaded: mode=%s, blocked_hashes=%zu",
             (g_mode == HookMode::BlockMatches ? "block" : "log"),
             g_blockedHashes.size());
}

bool IsHashBlocked(uint64_t fullHash, uint64_t maskHash) {
    for (uint64_t h : g_blockedHashes) {
        if (h == fullHash || h == maskHash) {
            return true;
        }
    }
    return false;
}

bool HandleLayeredDraw(const char* apiName, HWND hWnd, HDC hdcSrc,
                       const POINT* pptSrc, const SIZE* psize,
                       const BLENDFUNCTION* pblend, DWORD dwFlags) {
    EnterCriticalSection(&g_stateLock);
    ReloadConfigIfNeeded(false);

    int width = psize ? psize->cx : 0;
    int height = psize ? psize->cy : 0;
    if ((width <= 0 || height <= 0) && hWnd) {
        RECT r{};
        if (GetWindowRect(hWnd, &r)) {
            width = r.right - r.left;
            height = r.bottom - r.top;
        }
    }
    int srcX = pptSrc ? pptSrc->x : 0;
    int srcY = pptSrc ? pptSrc->y : 0;
    int alpha = pblend ? static_cast<int>(pblend->SourceConstantAlpha) : -1;

    uint64_t fullHash = 0;
    uint64_t maskHash = 0;
    bool hashed = HashLayeredSource(hdcSrc, srcX, srcY, width, height, &fullHash, &maskHash);

    if (g_mode == HookMode::LogOnly) {
        WriteLog("%s hwnd=%p size=%dx%d hdcSrc=%p alpha=%d flags=0x%lX hashed=%d full=0x%016llX mask=0x%016llX",
                 apiName, hWnd, width, height, hdcSrc, alpha, dwFlags,
                 hashed ? 1 : 0,
                 static_cast<unsigned long long>(fullHash),
                 static_cast<unsigned long long>(maskHash));
        LeaveCriticalSection(&g_stateLock);
        return false;
    }

    bool shouldSuppress = false;
    if (hashed) {
        if (IsHashBlocked(fullHash, maskHash)) {
            g_suppressActive = true;
            shouldSuppress = true;
            WriteLog("BLOCKED %s hwnd=%p full=0x%016llX mask=0x%016llX",
                     apiName, hWnd,
                     static_cast<unsigned long long>(fullHash),
                     static_cast<unsigned long long>(maskHash));
        } else {
            g_suppressActive = false;
        }
    } else if (g_suppressActive) {
        // Follow-up alpha/position update for an already-blocked burst
        shouldSuppress = true;
    }

    LeaveCriticalSection(&g_stateLock);

    if (shouldSuppress && g_origShowWindow && IsWindowVisible(hWnd)) {
        g_origShowWindow(hWnd, SW_HIDE);
    }
    return shouldSuppress;
}

BOOL WINAPI Hook_UpdateLayeredWindow(
    HWND hWnd, HDC hdcDst, POINT* pptDst, SIZE* psize,
    HDC hdcSrc, POINT* pptSrc, COLORREF crKey,
    BLENDFUNCTION* pblend, DWORD dwFlags) {
    if (IsTargetOsdWindow(hWnd)) {
        if (HandleLayeredDraw("UpdateLayeredWindow", hWnd, hdcSrc, pptSrc, psize, pblend, dwFlags)) {
            return TRUE;
        }
        BOOL res = g_origULW(hWnd, hdcDst, pptDst, psize, hdcSrc, pptSrc, crKey, pblend, dwFlags);
        EnterCriticalSection(&g_stateLock);
        bool reveal = (g_mode == HookMode::BlockMatches && g_logicallyVisible &&
                       !g_suppressActive && !IsWindowVisible(hWnd));
        LeaveCriticalSection(&g_stateLock);
        if (reveal && g_origShowWindow) {
            g_origShowWindow(hWnd, SW_SHOWNA);
        }
        return res;
    }
    return g_origULW(hWnd, hdcDst, pptDst, psize, hdcSrc, pptSrc, crKey, pblend, dwFlags);
}

BOOL WINAPI Hook_UpdateLayeredWindowIndirect(
    HWND hWnd, const UPDATELAYEREDWINDOWINFO* pULWInfo) {
    if (IsTargetOsdWindow(hWnd) && pULWInfo) {
        if (HandleLayeredDraw("UpdateLayeredWindowIndirect", hWnd,
                              pULWInfo->hdcSrc, pULWInfo->pptSrc,
                              pULWInfo->psize, pULWInfo->pblend,
                              pULWInfo->dwFlags)) {
            return TRUE;
        }
        BOOL res = g_origULWI(hWnd, pULWInfo);
        EnterCriticalSection(&g_stateLock);
        bool reveal = (g_mode == HookMode::BlockMatches && g_logicallyVisible &&
                       !g_suppressActive && !IsWindowVisible(hWnd));
        LeaveCriticalSection(&g_stateLock);
        if (reveal && g_origShowWindow) {
            g_origShowWindow(hWnd, SW_SHOWNA);
        }
        return res;
    }
    return g_origULWI(hWnd, pULWInfo);
}

BOOL WINAPI Hook_ShowWindow(HWND hWnd, int nCmdShow) {
    if (IsTargetOsdWindow(hWnd)) {
        EnterCriticalSection(&g_stateLock);
        ReloadConfigIfNeeded(false);
        bool hiding = (nCmdShow == SW_HIDE);
        bool suppressed = (!hiding && g_mode == HookMode::BlockMatches && g_suppressActive);
        if (g_mode == HookMode::LogOnly) {
            WriteLog("ShowWindow hwnd=%p nCmdShow=%d", hWnd, nCmdShow);
        } else if (hiding) {
            g_suppressActive = false;
            g_logicallyVisible = false;
        } else if (suppressed) {
            g_logicallyVisible = true;
            WriteLog("BLOCKED ShowWindow hwnd=%p nCmdShow=%d", hWnd, nCmdShow);
        } else {
            g_logicallyVisible = true;
        }
        LeaveCriticalSection(&g_stateLock);
        if (suppressed) {
            return TRUE;
        }
    }
    return g_origShowWindow(hWnd, nCmdShow);
}

BOOL WINAPI Hook_SetWindowPos(
    HWND hWnd, HWND hWndInsertAfter, int X, int Y, int cx, int cy, UINT uFlags) {
    if (IsTargetOsdWindow(hWnd)) {
        EnterCriticalSection(&g_stateLock);
        ReloadConfigIfNeeded(false);
        bool hiding = (uFlags & SWP_HIDEWINDOW) != 0;
        bool showing = (uFlags & SWP_SHOWWINDOW) != 0;
        bool suppressed = (showing && g_mode == HookMode::BlockMatches && g_suppressActive);
        if (g_mode == HookMode::LogOnly && (showing || hiding)) {
            WriteLog("SetWindowPos hwnd=%p pos=(%d,%d) size=%dx%d flags=0x%X",
                     hWnd, X, Y, cx, cy, uFlags);
        } else if (hiding) {
            g_suppressActive = false;
            g_logicallyVisible = false;
        } else if (suppressed) {
            g_logicallyVisible = true;
            WriteLog("BLOCKED SetWindowPos SWP_SHOWWINDOW hwnd=%p", hWnd);
        } else if (showing) {
            g_logicallyVisible = true;
        }
        LeaveCriticalSection(&g_stateLock);
        if (suppressed) {
            uFlags &= ~SWP_SHOWWINDOW;
            if (uFlags == 0) return TRUE;
        }
    }
    return g_origSetWindowPos(hWnd, hWndInsertAfter, X, Y, cx, cy, uFlags);
}

DWORD WINAPI InitThread(LPVOID) {
    InitializeCriticalSection(&g_stateLock);
    g_lockInit = true;

    std::wstring appDir = GetLocalAppDataDir() + L"\\AsusBatteryNotiBlock";
    EnsureDirExists(appDir);
    g_logPath = appDir + L"\\osd_hook.log";

    wchar_t modPath[MAX_PATH]{};
    GetModuleFileNameW(g_selfModule, modPath, MAX_PATH);
    std::wstring dllDir(modPath);
    size_t slash = dllDir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        dllDir.resize(slash);
    }
    g_configPath = dllDir + L"\\osd_hashes.txt";

    WriteLog("=== osd_hook.dll attached to PID=%lu ===", GetCurrentProcessId());
    EnterCriticalSection(&g_stateLock);
    ReloadConfigIfNeeded(true);
    LeaveCriticalSection(&g_stateLock);

    if (MH_Initialize() != MH_OK) {
        WriteLog("ERROR: MH_Initialize failed");
        return 1;
    }

    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (!user32) {
        WriteLog("ERROR: GetModuleHandleW(user32.dll) failed");
        return 1;
    }

    void* pULW = reinterpret_cast<void*>(GetProcAddress(user32, "UpdateLayeredWindow"));
    void* pULWI = reinterpret_cast<void*>(GetProcAddress(user32, "UpdateLayeredWindowIndirect"));
    void* pSW = reinterpret_cast<void*>(GetProcAddress(user32, "ShowWindow"));
    void* pSWP = reinterpret_cast<void*>(GetProcAddress(user32, "SetWindowPos"));

    if (pULW) MH_CreateHook(pULW, reinterpret_cast<void*>(&Hook_UpdateLayeredWindow),
                            reinterpret_cast<void**>(&g_origULW));
    if (pULWI) MH_CreateHook(pULWI, reinterpret_cast<void*>(&Hook_UpdateLayeredWindowIndirect),
                             reinterpret_cast<void**>(&g_origULWI));
    if (pSW) MH_CreateHook(pSW, reinterpret_cast<void*>(&Hook_ShowWindow),
                           reinterpret_cast<void**>(&g_origShowWindow));
    if (pSWP) MH_CreateHook(pSWP, reinterpret_cast<void*>(&Hook_SetWindowPos),
                            reinterpret_cast<void**>(&g_origSetWindowPos));

    if (MH_EnableHook(MH_ALL_HOOKS) != MH_OK) {
        WriteLog("ERROR: MH_EnableHook failed");
        return 1;
    }

    WriteLog("Hooks enabled (ULW=%p ULWI=%p SW=%p SWP=%p)", pULW, pULWI, pSW, pSWP);
    return 0;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_selfModule = hModule;
        DisableThreadLibraryCalls(hModule);
        HANDLE hThread = CreateThread(nullptr, 0, InitThread, nullptr, 0, nullptr);
        if (hThread) CloseHandle(hThread);
    } else if (reason == DLL_PROCESS_DETACH) {
        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
        if (g_lockInit) {
            DeleteCriticalSection(&g_stateLock);
            g_lockInit = false;
        }
    }
    return TRUE;
}
