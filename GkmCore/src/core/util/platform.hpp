#pragma once
#include <windows.h>
#include <shellapi.h>
#include <format>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

inline HWND primaryHwnd = nullptr;

inline HWND GetHWnd() {
    return primaryHwnd;
}
inline void SetHWnd(HWND h) {
    primaryHwnd = h;
}

struct RectSize {
    int width, height;
    bool IsLandscape() const { return width > height; }
    bool operator==(const RectSize&) const = default;
};

inline RectSize GetRectSize(const RECT& rc) {
    return {rc.right - rc.left, rc.bottom - rc.top};
}

inline std::optional<RectSize> GetClientSize() {
    RECT rc;
    if (!GetClientRect(GetHWnd(), &rc)) return std::nullopt;
    RectSize sz = GetRectSize(rc);
    if (sz.width <= 0 || sz.height <= 0) return std::nullopt;
    return sz;
}

inline bool GetWindowMonitorRect(HWND hWnd, RECT& rc) {
    HMONITOR hMon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfoW(hMon, &mi)) return false;
    rc = mi.rcMonitor;
    return true;
}

// Relaunches after a 3s delay (lets single-instance lock exit) then closes via WM_CLOSE
// to preserve the game's save/shutdown path. Thread-safe.
inline void RestartGame() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);

    // Skip exe path (quoted or unquoted) to extract launch args.
    const wchar_t* args = GetCommandLineW();
    if (*args == L'"') args = wcschr(args + 1, L'"'), args = args ? args + 1 : L"";
    while (*args && *args != L' ')
        args++;
    while (*args == L' ')
        args++;

    std::wstring cmd = std::format(L"/c timeout /t 3 /nobreak >nul & start \"\" \"{}\" {}", exe, args);
    ShellExecuteW(nullptr, L"open", L"cmd.exe", cmd.c_str(), nullptr, SW_HIDE);
    if (HWND hwnd = GetHWnd()) PostMessageW(hwnd, WM_CLOSE, 0, 0);
}

extern HINSTANCE moduleHandle;

// Current DLL directory with trailing backslash.
inline std::wstring DllDir() {
    static const std::wstring cached = []() -> std::wstring {
        wchar_t buf[MAX_PATH]{};
        if (GetModuleFileNameW(moduleHandle, buf, MAX_PATH)) {
            if (auto* slash = wcsrchr(buf, L'\\')) {
                *(slash + 1) = L'\0';
                return buf;
            }
        }
        return {};
    }();
    return cached;
}

inline std::string wstr_to_utf8(std::wstring_view w) {
    if (w.empty()) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return {};
    std::string r(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), r.data(), len, nullptr, nullptr);
    return r;
}

inline std::wstring utf8_to_wstr(std::string_view s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring r(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), r.data(), len);
    return r;
}

inline HMODULE gameAssemblyModule = nullptr;

inline HMODULE GetGameAssembly() {
    if (!gameAssemblyModule) gameAssemblyModule = GetModuleHandleW(L"GameAssembly.dll");
    return gameAssemblyModule;
}

inline bool IsCallerModule(void* caller, const wchar_t* moduleName) {
    static std::mutex cacheMutex;
    static std::unordered_map<std::wstring, HMODULE> moduleCache;
    HMODULE targetModule = nullptr;
    {
        std::scoped_lock lock(cacheMutex);
        auto it = moduleCache.find(moduleName);
        if (it == moduleCache.end()) {
            if (HMODULE hMod = GetModuleHandleW(moduleName))
                it = moduleCache.emplace(moduleName, hMod).first;
            else
                return false;
        }
        targetModule = it->second;
    }
    HMODULE hCaller = nullptr;
    GetModuleHandleExW(
        GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        static_cast<LPCWSTR>(caller), &hCaller
    );
    return hCaller == targetModule;
}
