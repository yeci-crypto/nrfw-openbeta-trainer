// ============================================================================
// Slim-only built-in loadout simulator window (WebView2 host).
// See slim_simulator.hpp. Embeds:
//   202 RCDATA slim_simulator.html (fetched at build time)
//   203 RCDATA slim_third_party/WebView2Loader.dll
// The WebView2 Runtime itself is shared with Microsoft Edge (Evergreen).
// ============================================================================
#include "slim_simulator.hpp"
#include "slim_diag.hpp"

#include <windows.h>
#include <objbase.h>

#include <string>

// The SDK header carries an MSVC-only #pragma warning; silence clang's
// unknown-pragma warning here (stderr warnings make the PS build wrapper abort).
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunknown-pragmas"
#include "WebView2.h"
#pragma clang diagnostic pop

namespace nrfw::slim {
namespace {

constexpr wchar_t kSimWindowClass[] = L"NrfwSlimSimulator";
constexpr wchar_t kSimWindowTitle[] = L"配装模拟器";
constexpr int kSimWindowWidth = 1600; // preferred/max width in pixels; height = full work area
constexpr int kSimWindowGap = 8;      // gap kept from the minimap window's edge
constexpr int kResSimulatorHtml = 202;
constexpr int kResWebView2Loader = 203;
constexpr int kResSyncBridge = 204;
constexpr wchar_t kSimVirtualHost[] = L"sim.local";
constexpr wchar_t kSimStartUrl[] = L"https://sim.local/index.html";

using CreateEnvFn = HRESULT(STDMETHODCALLTYPE*)(
    PCWSTR browserExecutableFolder, PCWSTR userDataFolder,
    ICoreWebView2EnvironmentOptions* environmentOptions,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* environmentCreatedHandler);

HWND g_simHwnd = nullptr;
ICoreWebView2Environment* g_env = nullptr;
ICoreWebView2Controller* g_ctrl = nullptr;
ICoreWebView2* g_wv = nullptr;
HMODULE g_loader = nullptr;
CreateEnvFn g_createEnv = nullptr;
std::wstring g_htmlDir;
std::wstring g_htmlPath;
bool g_classRegistered = false;
bool g_navLogged = false;
bool g_assetsReady = false;
bool g_envCreating = false;
bool g_comInitialized = false;
std::function<std::string()> g_syncProvider;

void StartEnvironment();

std::wstring LocalAppDataDir() {
    wchar_t buf[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return std::wstring(buf, n);
    wchar_t tmp[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, tmp)) return std::wstring(tmp);
    return L".";
}

std::wstring DataDir() {
    return LocalAppDataDir() + L"\\NRFWOpenBetaTrainer";
}

void EnsureDirectory(const std::wstring& dir) {
    if (dir.empty()) return;
    std::wstring cur;
    for (size_t i = 0; i < dir.size(); ++i) {
        cur.push_back(dir[i]);
        if (dir[i] == L'\\' && cur.size() > 3) CreateDirectoryW(cur.c_str(), nullptr);
    }
    CreateDirectoryW(dir.c_str(), nullptr);
}

bool WriteResourceToFile(HINSTANCE instance, int resId, const std::wstring& dest) {
    const HRSRC res = FindResourceW(instance, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!res) return false;
    const DWORD size = SizeofResource(instance, res);
    const HGLOBAL handle = LoadResource(instance, res);
    const void* data = handle ? LockResource(handle) : nullptr;
    if (!data || size == 0) return false;
    const HANDLE file = CreateFileW(dest.c_str(), GENERIC_WRITE, 0, nullptr,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(file, data, size, &written, nullptr);
    CloseHandle(file);
    return ok && written == size;
}

bool ReadResourceBytes(HINSTANCE instance, int resId, std::string& out) {
    out.clear();
    const HRSRC res = FindResourceW(instance, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!res) return false;
    const DWORD size = SizeofResource(instance, res);
    const HGLOBAL handle = LoadResource(instance, res);
    const void* data = handle ? LockResource(handle) : nullptr;
    if (!data || size == 0) return false;
    out.assign(static_cast<const char*>(data), size);
    return true;
}

std::string Base64Encode(const std::string& in) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((in.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 2 < in.size()) {
        const unsigned int v = (static_cast<unsigned char>(in[i]) << 16) |
                               (static_cast<unsigned char>(in[i + 1]) << 8) |
                               static_cast<unsigned char>(in[i + 2]);
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(tbl[(v >> 6) & 63]);
        out.push_back(tbl[v & 63]);
        i += 3;
    }
    const size_t rem = in.size() - i;
    if (rem == 1) {
        const unsigned int v = static_cast<unsigned char>(in[i]) << 16;
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out += "==";
    } else if (rem == 2) {
        const unsigned int v = (static_cast<unsigned char>(in[i]) << 16) |
                               (static_cast<unsigned char>(in[i + 1]) << 8);
        out.push_back(tbl[(v >> 18) & 63]);
        out.push_back(tbl[(v >> 12) & 63]);
        out.push_back(tbl[(v >> 6) & 63]);
        out.push_back('=');
    }
    return out;
}

// Writes the embedded simulator HTML with the sync bridge injected inside the
// page's main IIFE (so it can use the simulator's own state/functions). The
// anchor is the IIFE close right before the final </script>.
bool WriteSimulatorHtml(HINSTANCE instance, const std::wstring& dest) {
    std::string raw;
    if (!ReadResourceBytes(instance, kResSimulatorHtml, raw)) return false;
    std::string bridge;
    if (!ReadResourceBytes(instance, kResSyncBridge, bridge)) {
        diag::Log(L"SIM", L"sync bridge resource missing; page loaded without sync button");
        bridge.clear();
    }
    if (!bridge.empty()) {
        const std::string anchor = "\n})();\n\n</script>";
        const size_t pos = raw.rfind(anchor);
        if (pos == std::string::npos) {
            diag::Log(L"SIM", L"sync bridge anchor not found; page loaded without sync button");
        } else {
            raw.insert(pos, "\n" + bridge + "\n");
            diag::Log(L"SIM", L"sync bridge injected (%zu bytes)", bridge.size());
        }
    }
    // Skip rewriting when content is identical (avoids sharing races with a
    // page already loaded by WebView2 or another still-running instance).
    {
        const HANDLE rf = CreateFileW(dest.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (rf != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz{};
            bool same = false;
            if (GetFileSizeEx(rf, &sz) && sz.QuadPart == static_cast<LONGLONG>(raw.size())) {
                std::string existing(raw.size(), '\0');
                DWORD got = 0;
                same = ReadFile(rf, existing.data(), static_cast<DWORD>(existing.size()), &got, nullptr) &&
                       got == existing.size() && existing == raw;
            }
            CloseHandle(rf);
            if (same) return true;
        }
    }
    const HANDLE file = CreateFileW(dest.c_str(), GENERIC_WRITE, 0, nullptr,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(file, raw.data(), static_cast<DWORD>(raw.size()), &written, nullptr);
    CloseHandle(file);
    return ok && written == raw.size();
}

void ApplyBounds() {
    if (!g_ctrl || !g_simHwnd) return;
    RECT rc{};
    GetClientRect(g_simHwnd, &rc);
    g_ctrl->put_Bounds(rc);
}

void ReleaseWebView() {
    if (g_wv) {
        g_wv->Release();
        g_wv = nullptr;
    }
    if (g_ctrl) {
        g_ctrl->Close();
        g_ctrl->Release();
        g_ctrl = nullptr;
    }
    // Keep g_env alive after the window closes: the prewarmed WebView2
    // environment makes the next open near-instant. It is released in
    // ShutdownSimulator when the app exits.
    g_navLogged = false;
}

void TriggerGameSync() {
    if (!g_wv) return;
    std::string payload = "{\"ok\":false,\"reason\":\"not_in_world\"}";
    if (g_syncProvider) {
        std::string fromGame = g_syncProvider();
        if (!fromGame.empty()) payload = std::move(fromGame);
    }
    const std::string b64 = Base64Encode(payload);
    std::wstring script = L"window.__nrfwApplySync && window.__nrfwApplySync(\"";
    script.append(b64.begin(), b64.end());
    script += L"\")";
    const HRESULT hr = g_wv->ExecuteScript(script.c_str(), nullptr);
    diag::Log(L"SIM", L"sync request payload=%zu bytes hr=0x%08lX", payload.size(),
              static_cast<unsigned long>(hr));
}

class WebMsgHandler final : public ICoreWebView2WebMessageReceivedEventHandler {
    LONG ref_ = 1;

public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2WebMessageReceivedEventHandler) {
            *ppv = this;
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&ref_)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG c = InterlockedDecrement(&ref_);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* args) override {
        if (!args) return S_OK;
        LPWSTR msg = nullptr;
        if (FAILED(args->TryGetWebMessageAsString(&msg)) || !msg) return S_OK;
        const std::wstring text(msg);
        CoTaskMemFree(msg);
        if (text.find(L"nrfw-sync-request") != std::wstring::npos) {
            TriggerGameSync();
        } else if (text.find(L"nrfw-sync-result") != std::wstring::npos) {
            diag::Log(L"SIM", L"sync result: %ls", text.substr(0, 400).c_str());
        }
        return S_OK;
    }
};

class NavHandler final : public ICoreWebView2NavigationCompletedEventHandler {
    LONG ref_ = 1;

public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2NavigationCompletedEventHandler) {
            *ppv = this;
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&ref_)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG c = InterlockedDecrement(&ref_);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }
    HRESULT STDMETHODCALLTYPE Invoke(ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* args) override {
        BOOL ok = FALSE;
        COREWEBVIEW2_WEB_ERROR_STATUS st = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
        if (args) {
            args->get_IsSuccess(&ok);
            args->get_WebErrorStatus(&st);
        }
        if (ok) {
            if (!g_navLogged) {
                g_navLogged = true;
                diag::Log(L"SIM", L"navigation ok");
            }
        } else {
            diag::Log(L"SIM", L"navigation failed err=%d", static_cast<int>(st));
        }
        return S_OK;
    }
};

class CtlHandler final : public ICoreWebView2CreateCoreWebView2ControllerCompletedHandler {
    LONG ref_ = 1;

public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler) {
            *ppv = this;
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&ref_)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG c = InterlockedDecrement(&ref_);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Controller* controller) override {
        if (FAILED(hr) || !controller) {
            diag::Log(L"SIM", L"controller failed hr=0x%08lX", static_cast<unsigned long>(hr));
            return S_OK;
        }
        g_ctrl = controller;
        g_ctrl->AddRef();
        if (FAILED(g_ctrl->get_CoreWebView2(&g_wv)) || !g_wv) {
            diag::Log(L"SIM", L"get_CoreWebView2 failed");
            return S_OK;
        }
        g_wv->AddRef();

        ICoreWebView2Settings* settings = nullptr;
        if (SUCCEEDED(g_wv->get_Settings(&settings)) && settings) {
            settings->put_IsWebMessageEnabled(TRUE);
            settings->Release();
        }
        WebMsgHandler* mh = new WebMsgHandler();
        EventRegistrationToken msgToken{};
        g_wv->add_WebMessageReceived(mh, &msgToken);
        mh->Release();

        NavHandler* nh = new NavHandler();
        EventRegistrationToken token{};
        g_wv->add_NavigationCompleted(nh, &token);
        nh->Release();

        ApplyBounds();
        g_ctrl->put_IsVisible(TRUE);

        bool mapped = false;
        ICoreWebView2_3* wv3 = nullptr;
        if (SUCCEEDED(g_wv->QueryInterface(IID_ICoreWebView2_3, reinterpret_cast<void**>(&wv3))) && wv3) {
            const HRESULT mh = wv3->SetVirtualHostNameToFolderMapping(
                kSimVirtualHost, g_htmlDir.c_str(), COREWEBVIEW2_HOST_RESOURCE_ACCESS_KIND_ALLOW);
            wv3->Release();
            mapped = SUCCEEDED(mh);
        }
        if (mapped) {
            diag::Log(L"SIM", L"navigate virtual host");
            g_wv->Navigate(kSimStartUrl);
        } else {
            std::wstring url = L"file:///" + g_htmlPath;
            for (size_t i = 8; i < url.size(); ++i) {
                if (url[i] == L'\\') url[i] = L'/';
            }
            diag::Log(L"SIM", L"navigate file fallback");
            g_wv->Navigate(url.c_str());
        }
        return S_OK;
    }
};

// Creates the WebView2 controller on the current simulator window when both
// the window and the (possibly prewarmed) environment are ready.
void CreateControllerIfReady() {
    if (!g_env || !g_simHwnd || g_ctrl) return;
    CtlHandler* ch = new CtlHandler();
    const HRESULT h = g_env->CreateCoreWebView2Controller(g_simHwnd, ch);
    ch->Release();
    if (FAILED(h)) {
        diag::Log(L"SIM", L"CreateCoreWebView2Controller call failed hr=0x%08lX", static_cast<unsigned long>(h));
    }
}

class EnvHandler final : public ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler {
    LONG ref_ = 1;

public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler) {
            *ppv = this;
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&ref_)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG c = InterlockedDecrement(&ref_);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }
    HRESULT STDMETHODCALLTYPE Invoke(HRESULT hr, ICoreWebView2Environment* env) override {
        g_envCreating = false;
        if (FAILED(hr) || !env) {
            diag::Log(L"SIM", L"environment failed hr=0x%08lX", static_cast<unsigned long>(hr));
            if (g_simHwnd && IsWindow(g_simHwnd)) {
                MessageBoxW(g_simHwnd,
                            L"无法启动内置配装模拟器：需要 Microsoft Edge WebView2 运行时。\n"
                            L"Windows 11 通常已自带；如缺失请安装 WebView2 Runtime 后重试。",
                            kSimWindowTitle, MB_ICONERROR | MB_OK);
                DestroyWindow(g_simHwnd);
            }
            return S_OK;
        }
        g_env = env;
        g_env->AddRef();
        diag::Log(L"SIM", L"environment ready%s", g_simHwnd ? L" (open request pending)" : L" (prewarmed)");
        CreateControllerIfReady();
        return S_OK;
    }
};

void StartEnvironment() {
    if (g_env || g_envCreating || !g_createEnv) return;
    if (!g_comInitialized) {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        g_comInitialized = true;
    }
    const std::wstring userData = DataDir() + L"\\WebView2";
    EnsureDirectory(userData);
    g_envCreating = true;
    EnvHandler* eh = new EnvHandler();
    const HRESULT hr = g_createEnv(nullptr, userData.c_str(), nullptr, eh);
    eh->Release();
    if (FAILED(hr)) {
        g_envCreating = false;
        diag::Log(L"SIM", L"create environment failed hr=0x%08lX", static_cast<unsigned long>(hr));
        if (g_simHwnd && IsWindow(g_simHwnd)) {
            MessageBoxW(g_simHwnd,
                        L"无法启动内置配装模拟器：需要 Microsoft Edge WebView2 运行时。\n"
                        L"Windows 11 通常已自带；如缺失请安装 WebView2 Runtime 后重试。",
                        kSimWindowTitle, MB_ICONERROR | MB_OK);
            DestroyWindow(g_simHwnd);
        }
    }
}

LRESULT CALLBACK SimWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SIZE:
        ApplyBounds();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        ReleaseWebView();
        if (g_simHwnd == hwnd) g_simHwnd = nullptr;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

bool EnsureWindowClass(HINSTANCE instance) {
    if (g_classRegistered) return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SimWndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wc.hIconSm = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wc.lpszClassName = kSimWindowClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    g_classRegistered = true;
    return true;
}

bool EnsureLoader(HINSTANCE instance, std::wstring& error) {
    if (g_createEnv) return true;
    const std::wstring path = DataDir() + L"\\WebView2Loader.dll";
    // Reuse an already extracted loader first: overwriting a DLL that another
    // running instance (or a scanner) has open fails with a sharing violation
    // and used to surface as a misleading "no write permission" message.
    g_loader = LoadLibraryW(path.c_str());
    if (!g_loader) {
        if (!WriteResourceToFile(instance, kResWebView2Loader, path)) {
            error = L"无法写入内置 WebView2 加载器（文件可能被其他正在运行的小地图实例占用，请关闭多余实例后重试）。";
            return false;
        }
        g_loader = LoadLibraryW(path.c_str());
    }
    if (!g_loader) {
        error = L"无法加载内置 WebView2 加载器 (WebView2Loader.dll)。";
        return false;
    }
    g_createEnv = reinterpret_cast<CreateEnvFn>(
        reinterpret_cast<void*>(GetProcAddress(g_loader, "CreateCoreWebView2EnvironmentWithOptions")));
    if (!g_createEnv) {
        error = L"WebView2 加载器缺少所需导出函数。";
        return false;
    }
    return true;
}

} // namespace

void RequestSimulatorGameSync() {
    TriggerGameSync();
}

void SetSimulatorSyncProvider(std::function<std::string()> provider) {
    g_syncProvider = std::move(provider);
}

// Extract the embedded page + loader and start the WebView2 environment ahead
// of time, so the first click on the simulator button only has to create the
// controller and navigate. Failures are silent (the normal open path reports
// them); called on the UI thread from a one-shot timer after startup.
void PrewarmSimulator(HINSTANCE instance) {
    if (!instance) instance = GetModuleHandleW(nullptr);
    if (g_simHwnd || g_env || g_envCreating) return;
    const ULONGLONG t0 = GetTickCount64();
    if (!g_assetsReady) {
        const std::wstring data = DataDir();
        EnsureDirectory(data);
        g_htmlDir = data + L"\\simulator";
        EnsureDirectory(g_htmlDir);
        g_htmlPath = g_htmlDir + L"\\index.html";
        std::wstring error;
        if (!WriteSimulatorHtml(instance, g_htmlPath)) {
            diag::Log(L"SIM", L"prewarm skipped: html extract failed");
            return;
        }
        if (!EnsureLoader(instance, error)) {
            diag::Log(L"SIM", L"prewarm skipped: %ls", error.c_str());
            return;
        }
        g_assetsReady = true;
        diag::Log(L"SIM", L"prewarm assets ready in %llu ms", (unsigned long long)(GetTickCount64() - t0));
    }
    StartEnvironment();
}

bool OpenSimulatorWindow(HINSTANCE instance, HWND owner) {
    if (!instance) instance = GetModuleHandleW(nullptr);
    if (g_simHwnd && IsWindow(g_simHwnd)) {
        if (IsIconic(g_simHwnd)) ShowWindow(g_simHwnd, SW_RESTORE);
        ShowWindow(g_simHwnd, SW_SHOW);
        SetForegroundWindow(g_simHwnd);
        return true;
    }

    if (!g_assetsReady) {
        const std::wstring data = DataDir();
        EnsureDirectory(data);
        g_htmlDir = data + L"\\simulator";
        EnsureDirectory(g_htmlDir);
        g_htmlPath = g_htmlDir + L"\\index.html";
        std::wstring error;
        if (!WriteSimulatorHtml(instance, g_htmlPath)) {
            error = L"内置配装模拟器页面缺失。";
        } else {
            EnsureLoader(instance, error);
        }
        if (!error.empty()) {
            diag::Log(L"SIM", L"open failed: %ls", error.c_str());
            MessageBoxW(owner, error.c_str(), kSimWindowTitle, MB_ICONERROR | MB_OK);
            return false;
        }
        g_assetsReady = true;
    }
    if (!EnsureWindowClass(instance)) {
        MessageBoxW(owner, L"无法注册配装模拟器窗口。", kSimWindowTitle, MB_ICONERROR | MB_OK);
        return false;
    }

    // Place the simulator beside the minimap (never covering it): full work-area
    // height, up to 1600 px wide, on whichever side of the minimap has room.
    RECT mapRect{};
    bool haveMapRect = false;
    if (owner && IsWindow(owner) && GetWindowRect(owner, &mapRect)) haveMapRect = true;
    const HMONITOR mon = MonitorFromWindow(owner && IsWindow(owner) ? owner : nullptr,
                                           MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT work{};
    if (GetMonitorInfoW(mon, &mi)) {
        work = mi.rcWork;
    } else {
        work = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    if (!haveMapRect) {
        // Fallback: right edge of the work area, not covering anything known.
        mapRect = RECT{work.right, work.top, work.right, work.bottom};
    }

    int w = kSimWindowWidth;
    const int workW = static_cast<int>(work.right - work.left);
    if (w > workW) w = workW;
    int h = static_cast<int>(work.bottom - work.top);
    if (h < 320) h = 320;

    const int gap = kSimWindowGap;
    const int roomLeft = static_cast<int>(mapRect.left - work.left) - gap;
    const int roomRight = static_cast<int>(work.right - mapRect.right) - gap;
    int x = 0;
    if (roomLeft >= w) {
        x = static_cast<int>(mapRect.left) - gap - w;
    } else if (roomRight >= w) {
        x = static_cast<int>(mapRect.right) + gap;
    } else if (roomLeft >= roomRight) {
        // Not enough room on either side: keep the window on the wider side,
        // flush to the work edge (may only happen on very narrow displays).
        x = static_cast<int>(work.left);
    } else {
        x = static_cast<int>(work.right) - w;
    }
    const int y = static_cast<int>(work.top);

    g_simHwnd = CreateWindowExW(WS_EX_APPWINDOW, kSimWindowClass, kSimWindowTitle,
                                WS_POPUP | WS_CAPTION | WS_SYSMENU,
                                x, y, w, h, owner, nullptr, instance, nullptr);
    if (!g_simHwnd) {
        diag::Log(L"SIM", L"CreateWindow failed err=%lu", GetLastError());
        MessageBoxW(owner, L"无法创建配装模拟器窗口。", kSimWindowTitle, MB_ICONERROR | MB_OK);
        return false;
    }
    ShowWindow(g_simHwnd, SW_SHOW);
    UpdateWindow(g_simHwnd);
    diag::Log(L"SIM", L"open window %dx%d at (%d,%d) map=(%ld,%ld,%ld,%ld) work=(%ld,%ld,%ld,%ld) hwnd=%p",
              w, h, x, y, mapRect.left, mapRect.top, mapRect.right, mapRect.bottom,
              work.left, work.top, work.right, work.bottom, g_simHwnd);

    if (g_env) {
        diag::Log(L"SIM", L"using prewarmed environment");
        CreateControllerIfReady();
    } else {
        // Starts the environment; EnvHandler creates the controller once ready.
        StartEnvironment();
    }
    return true;
}

void ShutdownSimulator() {
    if (g_simHwnd && IsWindow(g_simHwnd)) {
        DestroyWindow(g_simHwnd);
    }
    g_simHwnd = nullptr;
    ReleaseWebView();
    if (g_env) {
        g_env->Release();
        g_env = nullptr;
    }
    g_envCreating = false;
}

bool IsSimulatorWindowOpen() {
    return g_simHwnd != nullptr && IsWindow(g_simHwnd) != FALSE;
}

} // namespace nrfw::slim
