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
#include <windowsx.h>
#include <objbase.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cwchar>
#include <string>
#include <vector>

// The SDK header carries an MSVC-only #pragma warning; silence clang's
// unknown-pragma warning here (stderr warnings make the PS build wrapper abort).
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunknown-pragmas"
#include "WebView2.h"
#pragma clang diagnostic pop

namespace nrfw::slim {
void EnsurePrewarmWindow();
namespace {

constexpr wchar_t kSimWindowClass[] = L"NrfwSlimSimulator";
constexpr wchar_t kSimWindowTitle[] = L"恶意不息配装模拟器";
constexpr int kSimWindowWidth = 1600; // preferred/max width in pixels; height = full work area
constexpr int kSimWindowGap = 8;      // gap kept from the minimap window's edge
constexpr int kResSimulatorHtml = 202;
constexpr int kResWebView2Loader = 203;
constexpr int kResSyncBridge = 204;
constexpr wchar_t kSimVirtualHost[] = L"sim.local";
constexpr wchar_t kSimStartUrl[] = L"https://sim.local/index.html";
// Runtime simulator updates: checked in the background on startup, cached in
// %LOCALAPPDATA%\NRFWOpenBetaTrainer\simulator\index.online.html and preferred
// over the build-time embedded fallback on every later run.
constexpr wchar_t kSimOnlineUrlPages[] = L"https://yeci-crypto.github.io/nrftw-simulator/index.html";
constexpr wchar_t kSimOnlineUrlRaw[] = L"https://raw.githubusercontent.com/yeci-crypto/nrftw-simulator/main/index.html";
constexpr const char kBridgeAnchor[] = "\n})();\n\n</script>";
constexpr size_t kMinSimulatorHtmlBytes = 500u * 1024u;
constexpr size_t kMaxSimulatorHtmlBytes = 24u * 1024u * 1024u;
constexpr DWORD kSimHttpConnectTimeoutMs = 8000u;
constexpr DWORD kSimHttpSendTimeoutMs = 10000u;
constexpr DWORD kSimHttpReceiveTimeoutMs = 30000u;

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
std::atomic<bool> g_onlineCheckStarted{false};
std::atomic<bool> g_onlineStop{false};
HANDLE g_onlineThread = nullptr;
// Borderless custom title bar (host-drawn) so the simulator window has no OS
// frame while keeping drag + close behaviour.
int g_simBarH = 34;
HFONT g_simTitleFont = nullptr;
bool g_closeHover = false;
bool g_closeTracking = false;
HWND g_simPrevForeground = nullptr;
bool g_simRestoring = false;
HINSTANCE g_instance = nullptr;
bool g_ctrlCreating = false;
constexpr UINT kSimMsgReload = WM_APP + 7;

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

bool ReadWholeFile(const std::wstring& path, std::string& out) {
    out.clear();
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(file, &sz) || sz.QuadPart < 0 || sz.QuadPart > static_cast<LONGLONG>(kMaxSimulatorHtmlBytes)) {
        CloseHandle(file);
        return false;
    }
    out.resize(static_cast<size_t>(sz.QuadPart));
    DWORD got = 0;
    const BOOL ok = out.empty() ||
                    (ReadFile(file, out.data(), static_cast<DWORD>(out.size()), &got, nullptr) && got == out.size());
    CloseHandle(file);
    if (!ok) out.clear();
    return ok;
}

// Write through a sibling temp file + atomic replace so a running WebView2 or a
// crash can never observe a half-written page.
bool WriteWholeFileAtomic(const std::wstring& path, const std::string& data) {
    const std::wstring tmp = path + L".tmp";
    const HANDLE file = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr,
                                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = data.empty() ||
                    (WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) &&
                     written == data.size());
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

bool ContainsNoCaseAscii(const std::string& haystack, size_t from, size_t count, const char* needle) {
    std::string folded;
    folded.reserve(std::min(count, haystack.size() - std::min(from, haystack.size())));
    const size_t end = std::min(haystack.size(), from + count);
    for (size_t i = from; i < end; ++i) {
        folded.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(haystack[i]))));
    }
    return folded.find(needle) != std::string::npos;
}

// A downloaded/cached page must be a complete simulator HTML document with the
// same main-IIFE closing anchor the sync bridge is injected into.
bool ValidSimulatorHtml(const std::string& raw) {
    if (raw.size() < kMinSimulatorHtmlBytes || raw.size() > kMaxSimulatorHtmlBytes) return false;
    const bool headOk = ContainsNoCaseAscii(raw, 0, 4096, "<!doctype html") ||
                        ContainsNoCaseAscii(raw, 0, 4096, "<html");
    const size_t tailLen = std::min<size_t>(8192, raw.size());
    const bool tailOk = ContainsNoCaseAscii(raw, raw.size() - tailLen, tailLen, "</html>");
    if (!headOk || !tailOk) return false;
    return raw.find(kBridgeAnchor) != std::string::npos;
}

std::wstring OnlineRawPath() {
    return g_htmlDir + L"\\index.online.html";
}

std::wstring OnlineEtagPath() {
    return g_htmlDir + L"\\index.online.etag";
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

// Prepares the served page from a raw simulator HTML: injects the sync bridge
// inside the page's main IIFE (so it can use the simulator's own state and
// functions). The anchor is the IIFE close right before the final </script>.
std::string PrepareServedHtml(HINSTANCE instance, const std::string& raw) {
    std::string page = raw;
    std::string bridge;
    if (!ReadResourceBytes(instance, kResSyncBridge, bridge)) {
        diag::Log(L"SIM", L"sync bridge resource missing; page loaded without sync button");
        bridge.clear();
    }
    if (!bridge.empty()) {
        const size_t pos = page.rfind(kBridgeAnchor);
        if (pos == std::string::npos) {
            diag::Log(L"SIM", L"sync bridge anchor not found; page loaded without sync button");
        } else {
            page.insert(pos, "\n" + bridge + "\n");
            diag::Log(L"SIM", L"sync bridge injected (%zu bytes)", bridge.size());
        }
    }
    return page;
}

// Runtime-cached online page wins over the build-time embedded fallback; the
// embedded copy is only used on first run or if the cache is missing/invalid.
bool LoadSimulatorSource(HINSTANCE instance, std::string& raw) {
    if (!g_htmlDir.empty() && ReadWholeFile(OnlineRawPath(), raw) && ValidSimulatorHtml(raw)) {
        diag::Log(L"SIM", L"using cached online page (%zu bytes)", raw.size());
        return true;
    }
    return ReadResourceBytes(instance, kResSimulatorHtml, raw);
}

bool WriteSimulatorHtml(HINSTANCE instance, const std::wstring& dest) {
    std::string raw;
    if (!LoadSimulatorSource(instance, raw)) return false;
    const std::string page = PrepareServedHtml(instance, raw);
    // Skip rewriting when content is identical (avoids sharing races with a
    // page already loaded by WebView2 or another still-running instance).
    {
        std::string existing;
        if (ReadWholeFile(dest, existing) && existing == page) return true;
    }
    return WriteWholeFileAtomic(dest, page);
}

// --------------------------------------------------- runtime simulator update
struct SimHttpGetResult {
    DWORD status = 0;
    std::string body;
    std::string etag;
};

bool ParseHttpsUrl(const std::wstring& url, std::wstring& host, std::wstring& path) {
    if (url.rfind(L"https://", 0) != 0) return false;
    const size_t start = 8;
    const size_t slash = url.find_first_of(L"/?", start);
    host = slash == std::wstring::npos ? url.substr(start) : url.substr(start, slash - start);
    if (host.empty() || host.find(L':') != std::wstring::npos) return false;
    path = slash == std::wstring::npos ? L"/" : url.substr(slash);
    if (path.empty() || path[0] != L'/') path = L"/" + path;
    return true;
}

bool HttpGetSimulatorPage(const std::wstring& url, const std::string& etag, SimHttpGetResult& out) {
    out = SimHttpGetResult{};
    std::wstring host, path;
    if (!ParseHttpsUrl(url, host, path)) return false;
    HINTERNET session = WinHttpOpen(L"NRFW-Slim-Simulator/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    DWORD connectTo = kSimHttpConnectTimeoutMs, sendTo = kSimHttpSendTimeoutMs, recvTo = kSimHttpReceiveTimeoutMs;
    WinHttpSetOption(session, WINHTTP_OPTION_CONNECT_TIMEOUT, &connectTo, sizeof(connectTo));
    WinHttpSetOption(session, WINHTTP_OPTION_SEND_TIMEOUT, &sendTo, sizeof(sendTo));
    WinHttpSetOption(session, WINHTTP_OPTION_RECEIVE_TIMEOUT, &recvTo, sizeof(recvTo));
    HINTERNET conn = WinHttpConnect(session, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!conn) {
        WinHttpCloseHandle(session);
        return false;
    }
    HINTERNET req = WinHttpOpenRequest(conn, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!req) {
        WinHttpCloseHandle(conn);
        WinHttpCloseHandle(session);
        return false;
    }
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    std::wstring headers = L"User-Agent: NRFW-Slim-Simulator/1.0\r\n"
                           L"Accept: text/html,*/*\r\n"
                           L"Cache-Control: no-cache\r\n";
    if (!etag.empty()) {
        headers += L"If-None-Match: ";
        for (char c : etag) headers.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
        headers += L"\r\n";
    }
    bool ok = false;
    if (WinHttpSendRequest(req, headers.c_str(), static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, statusSize = sizeof(status);
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
            out.status = status;
            if (status == 304) {
                ok = true;
            } else if (status == 200) {
                ok = true;
                DWORD etagLen = 0;
                WinHttpQueryHeaders(req, WINHTTP_QUERY_CUSTOM, L"ETag", WINHTTP_NO_OUTPUT_BUFFER,
                                    &etagLen, WINHTTP_HEADER_NAME_BY_INDEX);
                if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && etagLen > 0) {
                    std::wstring wide(etagLen / sizeof(wchar_t) + 1, L'\0');
                    if (WinHttpQueryHeaders(req, WINHTTP_QUERY_CUSTOM, L"ETag", wide.data(),
                                            &etagLen, WINHTTP_HEADER_NAME_BY_INDEX)) {
                        wide.resize(wcslen(wide.c_str()));
                        for (wchar_t ch : wide) {
                            if (ch >= 32 && ch < 127) out.etag.push_back(static_cast<char>(ch));
                        }
                    }
                }
                size_t total = 0;
                std::vector<char> buf(32768);
                for (;;) {
                    DWORD avail = 0;
                    if (!WinHttpQueryDataAvailable(req, &avail)) { ok = false; break; }
                    if (avail == 0) break;
                    const DWORD chunk = std::min<DWORD>(avail, static_cast<DWORD>(buf.size()));
                    DWORD readNow = 0;
                    if (!WinHttpReadData(req, buf.data(), chunk, &readNow) || readNow == 0) {
                        ok = false;
                        break;
                    }
                    if (total + readNow > kMaxSimulatorHtmlBytes) { ok = false; break; }
                    total += readNow;
                    out.body.append(buf.data(), readNow);
                }
            }
        }
    }
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return ok;
}

void StartOnlineRefresh(HINSTANCE instance);

DWORD WINAPI OnlineRefreshThreadProc(LPVOID param) {
    HINSTANCE instance = static_cast<HINSTANCE>(param);
    std::string cachedRaw;
    const bool hasCached = ReadWholeFile(OnlineRawPath(), cachedRaw) && ValidSimulatorHtml(cachedRaw);
    std::string etag;
    {
        std::string text;
        if (ReadWholeFile(OnlineEtagPath(), text)) {
            for (char c : text) {
                if (c == '\r' || c == '\n' || c == ' ') break;
                etag.push_back(c);
            }
        }
    }
    const wchar_t* urls[] = { kSimOnlineUrlPages, kSimOnlineUrlRaw };
    for (const wchar_t* url : urls) {
        if (g_onlineStop.load()) return 0;
        SimHttpGetResult res;
        if (!HttpGetSimulatorPage(url, etag, res)) {
            diag::Log(L"SIM", L"online check failed (network): %ls", url);
            continue;
        }
        if (res.status == 304) {
            diag::Log(L"SIM", L"online page up to date (304)");
            return 0;
        }
        if (res.status != 200) {
            diag::Log(L"SIM", L"online check HTTP %lu: %ls", static_cast<unsigned long>(res.status), url);
            continue;
        }
        if (!ValidSimulatorHtml(res.body)) {
            diag::Log(L"SIM", L"online page rejected (invalid HTML %zu bytes)", res.body.size());
            continue;
        }
        if (g_onlineStop.load()) return 0;
        const bool same = hasCached && res.body == cachedRaw;
        if (!same) {
            if (!WriteWholeFileAtomic(OnlineRawPath(), res.body)) {
                diag::Log(L"SIM", L"online page save failed (%zu bytes)", res.body.size());
                continue;
            }
            const std::string page = PrepareServedHtml(instance, res.body);
            if (!WriteWholeFileAtomic(g_htmlPath, page)) {
                diag::Log(L"SIM", L"online page activation failed (%zu bytes)", page.size());
                continue;
            }
            diag::Log(L"SIM", L"online page updated (%zu bytes) -> %ls", res.body.size(), url);
            if (g_simHwnd && IsWindow(g_simHwnd) && !IsWindowVisible(g_simHwnd)) {
                PostMessageW(g_simHwnd, kSimMsgReload, 0, 0);
                diag::Log(L"SIM", L"hidden warm page reloading with updated HTML");
            } else {
                diag::Log(L"SIM", L"updated page applies on next simulator open");
            }
        } else {
            diag::Log(L"SIM", L"online page unchanged (%zu bytes)", res.body.size());
        }
        if (!res.etag.empty()) WriteWholeFileAtomic(OnlineEtagPath(), res.etag);
        return 0;
    }
    return 0;
}

void StartOnlineRefresh(HINSTANCE instance) {
    bool expected = false;
    if (!g_onlineCheckStarted.compare_exchange_strong(expected, true)) return;
    if (g_htmlDir.empty() || g_htmlPath.empty()) {
        g_onlineCheckStarted.store(false);
        return;
    }
    g_onlineStop.store(false);
    g_onlineThread = CreateThread(nullptr, 0, OnlineRefreshThreadProc, instance, 0, nullptr);
    if (!g_onlineThread) {
        g_onlineCheckStarted.store(false);
        diag::Log(L"SIM", L"online check thread failed err=%lu", GetLastError());
    }
}

int SimDpi(HWND hwnd) {
    const UINT d = hwnd ? GetDpiForWindow(hwnd) : 96;
    return d ? static_cast<int>(d) : 96;
}

RECT SimCloseRect(HWND hwnd) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int bw = std::min<int>(MulDiv(46, SimDpi(hwnd), 96), rc.right);
    return RECT{rc.right - bw, 0, rc.right, g_simBarH};
}

void EnsureSimTitleFont(HWND hwnd) {
    if (g_simTitleFont) return;
    const int dpi = SimDpi(hwnd);
    g_simTitleFont = CreateFontW(-MulDiv(9, dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
}

void RestoreSimulatorForeground() {
    const HWND prev = g_simPrevForeground;
    g_simPrevForeground = nullptr;
    if (!prev || !IsWindow(prev)) {
        diag::Log(L"SIM", L"focus restore skipped: no previous foreground");
        return;
    }
    if (GetForegroundWindow() == prev) return;
    if (IsIconic(prev)) ShowWindow(prev, SW_RESTORE);
    const HWND fg = GetForegroundWindow();
    const DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const DWORD prevThread = GetWindowThreadProcessId(prev, nullptr);
    const DWORD curThread = GetCurrentThreadId();
    const bool a1 = fgThread != 0 && fgThread != curThread &&
                    AttachThreadInput(curThread, fgThread, TRUE) != FALSE;
    const bool a2 = prevThread != 0 && prevThread != curThread && prevThread != fgThread &&
                    AttachThreadInput(curThread, prevThread, TRUE) != FALSE;
    g_simRestoring = true;
    BringWindowToTop(prev);
    SetForegroundWindow(prev);
    if (GetForegroundWindow() != prev) {
        using SwitchFn = void(WINAPI*)(HWND, BOOL);
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        auto sw = user32 ? reinterpret_cast<SwitchFn>(
            reinterpret_cast<void*>(GetProcAddress(user32, "SwitchToThisWindow"))) : nullptr;
        if (sw) sw(prev, TRUE);
    }
    if (a2) AttachThreadInput(curThread, prevThread, FALSE);
    if (a1) AttachThreadInput(curThread, fgThread, FALSE);
    g_simRestoring = false;
    diag::Log(L"SIM", L"focus restore prev=%p fg=%p ok=%d", prev, GetForegroundWindow(),
              GetForegroundWindow() == prev ? 1 : 0);
}

void ApplyBounds() {
    if (!g_ctrl || !g_simHwnd) return;
    RECT rc{};
    GetClientRect(g_simHwnd, &rc);
    RECT body{0, g_simBarH, rc.right, rc.bottom};
    if (body.bottom < body.top) body.bottom = body.top;
    g_ctrl->put_Bounds(body);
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
        g_ctrlCreating = false;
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
    if (!g_env || !g_simHwnd || g_ctrl || g_ctrlCreating) return;
    g_ctrlCreating = true;
    CtlHandler* ch = new CtlHandler();
    const HRESULT h = g_env->CreateCoreWebView2Controller(g_simHwnd, ch);
    ch->Release();
    if (FAILED(h)) {
        g_ctrlCreating = false;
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
                            L"无法启动恶意不息配装模拟器：需要 Microsoft Edge WebView2 运行时。\n"
                            L"Windows 11 通常已自带；如缺失请安装 WebView2 Runtime 后重试。",
                            kSimWindowTitle, MB_ICONERROR | MB_OK);
                DestroyWindow(g_simHwnd);
            }
            return S_OK;
        }
        g_env = env;
        g_env->AddRef();
        diag::Log(L"SIM", L"environment ready%s", g_simHwnd ? L" (open request pending)" : L" (prewarmed)");
        if (!g_simHwnd && g_instance && g_assetsReady) EnsurePrewarmWindow();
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
                        L"无法启动恶意不息配装模拟器：需要 Microsoft Edge WebView2 运行时。\n"
                        L"Windows 11 通常已自带；如缺失请安装 WebView2 Runtime 后重试。",
                        kSimWindowTitle, MB_ICONERROR | MB_OK);
            DestroyWindow(g_simHwnd);
        }
    }
}

void PaintSimChrome(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(hwnd, &ps);
    if (!dc) return;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int dpi = SimDpi(hwnd);
    const int barH = g_simBarH;
    const RECT bar{0, 0, rc.right, barH};
    HBRUSH bg = CreateSolidBrush(RGB(0x14, 0x13, 0x14));
    FillRect(dc, &bar, bg);
    DeleteObject(bg);
    const RECT closeRc = SimCloseRect(hwnd);
    if (g_closeHover) {
        HBRUSH hover = CreateSolidBrush(RGB(0xC4, 0x2B, 0x1C));
        FillRect(dc, &closeRc, hover);
        DeleteObject(hover);
    }
    // Title text
    EnsureSimTitleFont(hwnd);
    HGDIOBJ oldFont = g_simTitleFont ? SelectObject(dc, g_simTitleFont) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(0xE8, 0xE4, 0xE1));
    RECT trc{MulDiv(12, dpi, 96), 0, closeRc.left - MulDiv(8, dpi, 96), barH};
    DrawTextW(dc, kSimWindowTitle, -1, &trc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (oldFont) SelectObject(dc, oldFont);
    // Close X (2px stroke, matches minimap rim icon language)
    const int cx = (closeRc.left + closeRc.right) / 2;
    const int cy = (closeRc.top + closeRc.bottom) / 2;
    const int r = MulDiv(5, dpi, 96);
    const int penW = std::max(1, MulDiv(2, dpi, 96));
    HPEN pen = CreatePen(PS_SOLID, penW, g_closeHover ? RGB(0xFF, 0xFF, 0xFF) : RGB(0xC8, 0xC4, 0xC4));
    HGDIOBJ op = SelectObject(dc, pen);
    MoveToEx(dc, cx - r, cy - r, nullptr);
    LineTo(dc, cx + r + 1, cy + r + 1);
    MoveToEx(dc, cx + r, cy - r, nullptr);
    LineTo(dc, cx - r - 1, cy + r + 1);
    SelectObject(dc, op);
    DeleteObject(pen);
    // Subtle divider under the title bar
    HPEN line = CreatePen(PS_SOLID, 1, RGB(0x2A, 0x28, 0x2A));
    HGDIOBJ lp = SelectObject(dc, line);
    MoveToEx(dc, 0, barH - 1, nullptr);
    LineTo(dc, rc.right, barH - 1);
    SelectObject(dc, lp);
    DeleteObject(line);
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK SimWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        const int dpi = SimDpi(hwnd);
        g_simBarH = MulDiv(34, dpi, 96);
        EnsureSimTitleFont(hwnd);
        return 0;
    }
    case WM_DPICHANGED: {
        if (g_simTitleFont) {
            DeleteObject(g_simTitleFont);
            g_simTitleFont = nullptr;
        }
        g_simBarH = MulDiv(34, SimDpi(hwnd), 96);
        EnsureSimTitleFont(hwnd);
        const RECT* suggested = reinterpret_cast<const RECT*>(lp);
        if (suggested) {
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        ApplyBounds();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_SIZE:
        ApplyBounds();
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_PAINT:
        PaintSimChrome(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &pt);
        RECT rc{};
        GetClientRect(hwnd, &rc);
        if (pt.y >= 0 && pt.y < g_simBarH && pt.x >= 0 && pt.x < rc.right) {
            const RECT cr = SimCloseRect(hwnd);
            return PtInRect(&cr, pt) ? HTCLIENT : HTCAPTION;
        }
        return HTCLIENT;
    }
    case WM_NCLBUTTONDBLCLK:
        return 0; // no maximize on title-bar double click
    case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        const RECT cr = SimCloseRect(hwnd);
        const bool hov = pt.y >= 0 && pt.y < g_simBarH && PtInRect(&cr, pt);
        if (hov != g_closeHover) {
            g_closeHover = hov;
            InvalidateRect(hwnd, &cr, FALSE);
        }
        if (!g_closeTracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd, 0};
            if (TrackMouseEvent(&tme)) g_closeTracking = true;
        }
        return 0;
    }
    case WM_MOUSELEAVE: {
        g_closeTracking = false;
        if (g_closeHover) {
            g_closeHover = false;
            RECT cr = SimCloseRect(hwnd);
            InvalidateRect(hwnd, &cr, FALSE);
        }
        return 0;
    }
    case WM_SETCURSOR: {
        if (LOWORD(lp) == HTCLIENT) {
            POINT pt{};
            GetCursorPos(&pt);
            ScreenToClient(hwnd, &pt);
            const RECT cr = SimCloseRect(hwnd);
            SetCursor(LoadCursorW(nullptr, (pt.y >= 0 && pt.y < g_simBarH && PtInRect(&cr, pt))
                                               ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    }
    case WM_LBUTTONDOWN: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        const RECT cr = SimCloseRect(hwnd);
        if (pt.y >= 0 && pt.y < g_simBarH && PtInRect(&cr, pt)) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        break;
    }
    case WM_ACTIVATE: {
        if (LOWORD(wp) == WA_INACTIVE && !g_simRestoring) {
            const HWND next = reinterpret_cast<HWND>(lp);
            if (next && next != hwnd && IsWindow(next)) {
                DWORD pid = 0;
                GetWindowThreadProcessId(next, &pid);
                if (pid != GetCurrentProcessId()) g_simPrevForeground = next;
            }
        }
        return 0;
    }
    case WM_CLOSE:
        // Hand focus back while the simulator is still the active foreground
        // window (our process holds foreground rights); hiding/destroying first
        // triggers WM_ACTIVATE(WA_INACTIVE) and can lose the foreground lock.
        RestoreSimulatorForeground();
        // Keep the window and its loaded WebView2 page alive but hidden: the next
        // open only shows the window (instant) instead of re-creating the
        // controller and re-parsing the ~4 MB simulator page.
        ShowWindow(hwnd, SW_HIDE);
        g_closeHover = false;
        g_closeTracking = false;
        diag::Log(L"SIM", L"window hidden for reuse");
        return 0;
    case kSimMsgReload:
        if (g_wv) g_wv->Reload();
        return 0;
    case WM_DESTROY:
        ReleaseWebView();
        if (g_simTitleFont) {
            DeleteObject(g_simTitleFont);
            g_simTitleFont = nullptr;
        }
        if (g_simHwnd == hwnd) g_simHwnd = nullptr;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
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

bool FileMatchesResource(HINSTANCE instance, int resId, const std::wstring& path) {
    std::string expected;
    if (!ReadResourceBytes(instance, resId, expected)) return false;
    std::string actual;
    return ReadWholeFile(path, actual) && actual == expected;
}

bool EnsureLoader(HINSTANCE instance, std::wstring& error) {
    if (g_createEnv) return true;
    const std::wstring path = DataDir() + L"\\WebView2Loader.dll";
    // Only load the extracted loader when it is byte-identical to the embedded
    // copy; otherwise rewrite it from the resource first (prevents running a
    // tampered/stale DLL left in %LOCALAPPDATA%). Reuse avoids sharing
    // violations with a scanner holding the file open.
    if (!FileMatchesResource(instance, kResWebView2Loader, path)) {
        if (!WriteResourceToFile(instance, kResWebView2Loader, path)) {
            error = L"无法写入内置 WebView2 加载器（文件可能被其他正在运行的小地图实例占用，请关闭多余实例后重试）。";
            return false;
        }
    }
    g_loader = LoadLibraryW(path.c_str());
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
// of time, then create the simulator window hidden and load the page into it so
// the first click only has to show an already-rendered window. Failures are
// silent (the normal open path reports them); called on the UI thread from a
// one-shot timer after startup.
void PrewarmSimulator(HINSTANCE instance) {
    if (!instance) instance = GetModuleHandleW(nullptr);
    g_instance = instance;
    if (g_simHwnd) return;
    const ULONGLONG t0 = GetTickCount64();
    if (!g_assetsReady) {
        if (g_env || g_envCreating) return;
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
    StartOnlineRefresh(instance);
    EnsurePrewarmWindow();
}

// Beside the minimap (never covering it): full work-area height, up to 1600 px
// wide, on whichever side of the minimap has room.
bool ComputeSimBounds(HWND owner, int& x, int& y, int& w, int& h, RECT& mapRect, RECT& work) {
    bool haveMapRect = false;
    if (owner && IsWindow(owner) && GetWindowRect(owner, &mapRect)) haveMapRect = true;
    const HMONITOR mon = MonitorFromWindow(owner && IsWindow(owner) ? owner : nullptr,
                                           MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        work = mi.rcWork;
    } else {
        work = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    if (!haveMapRect) mapRect = RECT{work.right, work.top, work.right, work.bottom};
    w = kSimWindowWidth;
    const int workW = static_cast<int>(work.right - work.left);
    if (w > workW) w = workW;
    h = static_cast<int>(work.bottom - work.top);
    if (h < 320) h = 320;
    const int gap = kSimWindowGap;
    const int roomLeft = static_cast<int>(mapRect.left - work.left) - gap;
    const int roomRight = static_cast<int>(work.right - mapRect.right) - gap;
    if (roomLeft >= w) {
        x = static_cast<int>(mapRect.left) - gap - w;
    } else if (roomRight >= w) {
        x = static_cast<int>(mapRect.right) + gap;
    } else if (roomLeft >= roomRight) {
        x = static_cast<int>(work.left);
    } else {
        x = static_cast<int>(work.right) - w;
    }
    y = static_cast<int>(work.top);
    return true;
}

void CapturePrevForegroundExcluding(HWND fallback = nullptr) {
    g_simPrevForeground = nullptr;
    auto external = [](HWND h) {
        if (!h || !IsWindow(h)) return false;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        return pid != GetCurrentProcessId();
    };
    const HWND fg = GetForegroundWindow();
    if (external(fg)) g_simPrevForeground = fg;
    else if (external(fallback)) g_simPrevForeground = fallback;
}

bool CreateSimulatorWindowInternal(HINSTANCE instance, HWND owner, bool show, HWND fallbackForeground = nullptr) {
    if (!EnsureWindowClass(instance)) return false;
    if (g_simHwnd && IsWindow(g_simHwnd)) return true;
    int x = 0, y = 0, w = 0, h = 0;
    RECT mapRect{}, work{};
    ComputeSimBounds(owner, x, y, w, h, mapRect, work);
    if (show) CapturePrevForegroundExcluding(fallbackForeground);
    g_simHwnd = CreateWindowExW(WS_EX_APPWINDOW, kSimWindowClass, kSimWindowTitle,
                                WS_POPUP, x, y, w, h, owner, nullptr, instance, nullptr);
    if (!g_simHwnd) {
        diag::Log(L"SIM", L"CreateWindow failed err=%lu", GetLastError());
        return false;
    }
    if (show) {
        ShowWindow(g_simHwnd, SW_SHOW);
        UpdateWindow(g_simHwnd);
        diag::Log(L"SIM", L"open window %dx%d at (%d,%d) map=(%ld,%ld,%ld,%ld) work=(%ld,%ld,%ld,%ld) hwnd=%p",
                  w, h, x, y, mapRect.left, mapRect.top, mapRect.right, mapRect.bottom,
                  work.left, work.top, work.right, work.bottom, g_simHwnd);
    } else {
        diag::Log(L"SIM", L"prewarm window created hidden %dx%d hwnd=%p", w, h, g_simHwnd);
    }
    if (g_env) {
        CreateControllerIfReady();
    } else {
        StartEnvironment();
    }
    return true;
}

void EnsurePrewarmWindow() {
    if (g_simHwnd || !g_assetsReady || !g_instance) return;
    if (g_htmlDir.empty() || g_htmlPath.empty()) return;
    CreateSimulatorWindowInternal(g_instance, nullptr, false);
}

bool OpenSimulatorWindow(HINSTANCE instance, HWND owner, HWND fallbackForeground) {
    if (!instance) instance = GetModuleHandleW(nullptr);
    g_instance = instance;
    if (g_simHwnd && IsWindow(g_simHwnd)) {
        const bool visible = IsWindowVisible(g_simHwnd) != FALSE;
        if (visible && !IsIconic(g_simHwnd)) {
            ShowWindow(g_simHwnd, SW_SHOW);
            SetForegroundWindow(g_simHwnd);
            return true;
        }
        // Hidden warm window: reposition beside the minimap and show; the page
        // is already loaded and rendered, so this is near-instant.
        int x = 0, y = 0, w = 0, h = 0;
        RECT mapRect{}, work{};
        ComputeSimBounds(owner, x, y, w, h, mapRect, work);
        CapturePrevForegroundExcluding(fallbackForeground);
        SetWindowPos(g_simHwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        if (IsIconic(g_simHwnd)) ShowWindow(g_simHwnd, SW_RESTORE);
        ShowWindow(g_simHwnd, SW_SHOW);
        UpdateWindow(g_simHwnd);
        if (!g_ctrl && g_env) CreateControllerIfReady();
        diag::Log(L"SIM", L"show warm window %dx%d at (%d,%d) loaded=%d", w, h, x, y, g_ctrl ? 1 : 0);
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
            error = L"恶意不息配装模拟器页面缺失。";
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
    StartOnlineRefresh(instance);
    if (!EnsureWindowClass(instance)) {
        MessageBoxW(owner, L"无法注册恶意不息配装模拟器窗口。", kSimWindowTitle, MB_ICONERROR | MB_OK);
        return false;
    }
    if (!CreateSimulatorWindowInternal(instance, owner, true, fallbackForeground)) {
        MessageBoxW(owner, L"无法创建恶意不息配装模拟器窗口。", kSimWindowTitle, MB_ICONERROR | MB_OK);
        return false;
    }
    if (g_env && !g_ctrl && IsWindowVisible(g_simHwnd)) CreateControllerIfReady();
    return true;
}

void ShutdownSimulator() {
    g_onlineStop.store(true);
    if (g_onlineThread) {
        if (WaitForSingleObject(g_onlineThread, 0) == WAIT_OBJECT_0) CloseHandle(g_onlineThread);
        g_onlineThread = nullptr;
    }
    if (g_simHwnd && IsWindow(g_simHwnd)) {
        RestoreSimulatorForeground();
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
    return g_simHwnd != nullptr && IsWindow(g_simHwnd) != FALSE &&
           IsWindowVisible(g_simHwnd) != FALSE;
}

} // namespace nrfw::slim
