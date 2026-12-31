// ============================================================================
// Copyright (c) 2026 MoonKnight (Venompool888 / venompool). All Rights Reserved.
// NON-COMMERCIAL ATTRIBUTION LICENSE - 100% FREE / NOT FOR SALE.
// Official channels: https://github.com/Venompool888/nrfw-openbeta-trainer
//                    https://pan.quark.cn/s/f2975fac53da
// Free non-commercial sharing & derivative works are permitted ONLY if 100%
// free with full MoonKnight / Venompool888 attribution preserved. Commercial
// use, monetization, resale, paid bundling, or removing author attribution
// (manually or via automated/AI tools) is strictly prohibited.
// See LICENSE and NOTICE in the repository root.
// ============================================================================
#include "slim_autoupdate.hpp"
#include "slim_diag.hpp"

#include <windows.h>
#include <bcrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace nrfw::slim {
namespace {

constexpr const wchar_t* kApiUrl =
    L"https://api.github.com/repos/yeci-crypto/nrfw-openbeta-trainer/releases?per_page=15";
constexpr const wchar_t* kAtomUrl =
    L"https://github.com/yeci-crypto/nrfw-openbeta-trainer/releases.atom";
constexpr const wchar_t* kExpandedAssetsBase =
    L"https://github.com/yeci-crypto/nrfw-openbeta-trainer/releases/expanded_assets/";
constexpr const wchar_t* kRepoDownloadBase =
    L"https://github.com/yeci-crypto/nrfw-openbeta-trainer/releases/download/";
constexpr const wchar_t* kUserAgent = L"NRFW-Slim-Updater/1.0";
constexpr const wchar_t* kSlimAssetPrefix = L"NRFW_Slim_Trainer_v";
constexpr std::string_view kSlimTagPrefix = "slim-v";
constexpr size_t kMaxApiBytes = 1024u * 1024u;
constexpr size_t kMaxManifestBytes = 256u * 1024u;
constexpr size_t kMaxAtomBytes = 1024u * 1024u;
constexpr size_t kMaxExpandedBytes = 2u * 1024u * 1024u;
constexpr size_t kMaxAssetBytes = 64u * 1024u * 1024u;
constexpr DWORD kCheckIntervalMs = 30u * 60u * 1000u;
constexpr DWORD kStatusClearMs = 15000u;
constexpr DWORD kHttpConnectTimeoutMs = 8000u;
constexpr DWORD kHttpSendTimeoutMs = 10000u;
constexpr DWORD kHttpReceiveTimeoutMs = 30000u;

std::mutex g_statusMutex;
AutoUpdateStatus g_status;
std::atomic<bool> g_busy{false};
std::atomic<bool> g_initialized{false};
std::atomic<ULONGLONG> g_lastCheckMs{0};
std::atomic<bool> g_lastCheckFailed{false};
std::wstring g_manifestUrl;
HWND g_ownerHwnd = nullptr;

void SetStatus(AutoUpdatePhase phase, std::wstring message, bool isError = false) {
    std::lock_guard<std::mutex> lock(g_statusMutex);
    g_status.phase = phase;
    g_status.message = std::move(message);
    g_status.isError = isError;
}

void ClearStatusIfStale() {
    const ULONGLONG now = GetTickCount64();
    std::lock_guard<std::mutex> lock(g_statusMutex);
    if (g_status.phase == AutoUpdatePhase::Failed && now - g_lastCheckMs.load() >= kStatusClearMs) {
        g_status = AutoUpdateStatus{};
    }
}

// --------------------------------------------------------------- small utils
std::wstring ToLowerWide(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

std::string ToLowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool StartsWithIgnoreCase(std::wstring_view text, std::wstring_view prefix) {
    if (text.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (towlower(text[i]) != towlower(prefix[i])) return false;
    }
    return true;
}

std::wstring DirectoryOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring{} : path.substr(0, slash);
}

std::wstring JoinPath(const std::wstring& dir, const std::wstring& leaf) {
    if (dir.empty()) return leaf;
    const wchar_t last = dir.back();
    return (last == L'\\' || last == L'/') ? dir + leaf : dir + L"\\" + leaf;
}

std::wstring GetTempDir() {
    wchar_t buf[MAX_PATH + 1]{};
    const DWORD n = GetTempPathW(MAX_PATH, buf);
    return n > 0 && n <= MAX_PATH ? std::wstring(buf, n) : std::wstring{};
}

std::wstring GetOwnExePath() {
    wchar_t buf[MAX_PATH * 2]{};
    const DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 2);
    return n > 0 && n < MAX_PATH * 2 ? std::wstring(buf, n) : std::wstring{};
}

bool IsHex(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// ------------------------------------------------------------ SHA-256 (BCrypt)
bool ComputeFileSha256(const std::wstring& path, std::string& outHexLower) {
    outHexLower.clear();
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;

    BCRYPT_ALG_HANDLE alg = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0;
    DWORD objLen = 0, hashLen = 0, cb = 0;
    if (ok) {
        ok = BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen),
                               sizeof(objLen), &cb, 0) >= 0 && objLen > 0;
    }
    if (ok) {
        cb = 0;
        ok = BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen),
                               sizeof(hashLen), &cb, 0) >= 0 && hashLen == 32;
    }
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::vector<UCHAR> obj;
    if (ok) {
        obj.resize(objLen);
        ok = BCryptCreateHash(alg, &hash, obj.data(), objLen, nullptr, 0, 0) >= 0;
    }
    if (ok) {
        std::vector<UCHAR> chunk(65536);
        for (;;) {
            DWORD readNow = 0;
            if (!ReadFile(file, chunk.data(), static_cast<DWORD>(chunk.size()), &readNow, nullptr)) {
                ok = false;
                break;
            }
            if (readNow == 0) break;
            if (BCryptHashData(hash, chunk.data(), readNow, 0) < 0) {
                ok = false;
                break;
            }
        }
    }
    if (ok) {
        UCHAR digest[32]{};
        ok = BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
        if (ok) {
            static constexpr char kHex[] = "0123456789abcdef";
            outHexLower.reserve(64);
            for (UCHAR b : digest) {
                outHexLower.push_back(kHex[(b >> 4) & 0x0Fu]);
                outHexLower.push_back(kHex[b & 0x0Fu]);
            }
        }
    }
    if (hash) BCryptDestroyHash(hash);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);
    return ok;
}

// ------------------------------------------------------------ minimal JSON
struct Json {
    std::string_view s;
    size_t i = 0;

    void SkipWs() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
    }

    bool ParseString(std::string& out) {
        out.clear();
        if (i >= s.size() || s[i] != '"') return false;
        ++i;
        while (i < s.size()) {
            const unsigned char c = static_cast<unsigned char>(s[i++]);
            if (c == '"') return true;
            if (c == '\\') {
                if (i >= s.size()) return false;
                const char esc = s[i++];
                switch (esc) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (i + 4 > s.size()) return false;
                        unsigned code = 0;
                        for (int k = 0; k < 4; ++k) {
                            const char h = s[i++];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                            else return false;
                        }
                        if (code < 0x80) {
                            out.push_back(static_cast<char>(code));
                        } else if (code < 0x800) {
                            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        } else {
                            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
                            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                        }
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
        return false;
    }

    // Skips one complete JSON value; returns false on malformed input or depth > 64.
    bool SkipValue(int depth = 0) {
        if (depth > 64) return false;
        SkipWs();
        const size_t start = i;
        if (i >= s.size()) return false;
        const char c = s[i];
        if (c == '"') {
            std::string tmp;
            return ParseString(tmp);
        }
        if (c == '{') {
            ++i;
            for (;;) {
                SkipWs();
                if (i >= s.size()) return false;
                if (s[i] == '}') { ++i; return true; }
                if (s[i] != '"') return false;
                std::string key;
                if (!ParseString(key)) return false;
                SkipWs();
                if (i >= s.size() || s[i] != ':') return false;
                ++i;
                if (!SkipValue(depth + 1)) return false;
                SkipWs();
                if (i >= s.size()) return false;
                if (s[i] == ',') { ++i; continue; }
                return s[i] == '}' ? (++i, true) : false;
            }
        }
        if (c == '[') {
            ++i;
            for (;;) {
                SkipWs();
                if (i >= s.size()) return false;
                if (s[i] == ']') { ++i; return true; }
                if (!SkipValue(depth + 1)) return false;
                SkipWs();
                if (i >= s.size()) return false;
                if (s[i] == ',') { ++i; continue; }
                return s[i] == ']' ? (++i, true) : false;
            }
        }
        while (i < s.size() && s[i] != ',' && s[i] != ']' && s[i] != '}' &&
               s[i] != ' ' && s[i] != '\t' && s[i] != '\r' && s[i] != '\n') {
            ++i;
        }
        return i > start;
    }

    // Finds a top-level member inside an object value starting at s[pos] == '{'.
    bool FindMember(size_t pos, std::string_view key, size_t& valuePos) {
        valuePos = std::string::npos;
        if (pos >= s.size() || s[pos] != '{') return false;
        size_t k = pos + 1;
        for (;;) {
            Json sub{s, k};
            sub.SkipWs();
            if (sub.i >= s.size()) return false;
            if (s[sub.i] == '}') return false;
            if (s[sub.i] != '"') return false;
            std::string name;
            if (!sub.ParseString(name)) return false;
            sub.SkipWs();
            if (sub.i >= s.size() || s[sub.i] != ':') return false;
            ++sub.i;
            sub.SkipWs();
            const size_t vp = sub.i;
            Json val{s, vp};
            if (!val.SkipValue()) return false;
            if (name == key) {
                valuePos = vp;
                return true;
            }
            k = val.i;
            sub.i = k;
            sub.SkipWs();
            if (sub.i >= s.size()) return false;
            if (s[sub.i] == ',') { k = sub.i + 1; continue; }
            return false;
        }
    }

    bool GetStringMember(size_t objPos, std::string_view key, std::string& out) {
        size_t vp = std::string::npos;
        if (!FindMember(objPos, key, vp) || vp >= s.size() || s[vp] != '"') return false;
        Json sub{s, vp};
        return sub.ParseString(out);
    }

    bool GetBoolMember(size_t objPos, std::string_view key, bool& out) {
        size_t vp = std::string::npos;
        if (!FindMember(objPos, key, vp)) return false;
        const std::string_view tok = s.substr(vp, std::min<size_t>(s.size() - vp, 5));
        if (tok.substr(0, 4) == "true") { out = true; return true; }
        if (tok.substr(0, 5) == "false") { out = false; return true; }
        return false;
    }

    bool GetUIntMember(size_t objPos, std::string_view key, uint64_t& out) {
        size_t vp = std::string::npos;
        if (!FindMember(objPos, key, vp)) return false;
        size_t k = vp;
        uint64_t val = 0;
        while (k < s.size() && s[k] >= '0' && s[k] <= '9') {
            val = val * 10u + static_cast<uint64_t>(s[k] - '0');
            ++k;
        }
        if (k == vp) return false;
        out = val;
        return true;
    }
};

std::string ExtractSha256FromBody(std::string_view body) {
    const std::string needle = "sha-256";
    const std::string lower = ToLowerAscii(std::string(body));
    size_t from = 0;
    while (from < lower.size()) {
        const size_t pos = lower.find(needle, from);
        if (pos == std::string::npos) break;
        const size_t end = std::min(lower.size(), pos + 120);
        const size_t begin = pos + needle.size();
        for (size_t h = begin; h + 64 <= end; ++h) {
            if (h > begin && IsHex(lower[h - 1])) continue;
            bool allHex = true;
            for (size_t j = 0; j < 64; ++j) {
                if (!IsHex(lower[h + j])) { allHex = false; break; }
            }
            if (allHex) return lower.substr(h, 64);
        }
        from = pos + needle.size();
    }
    return {};
}

bool ParseSlimTag(std::string_view tag, int ver[3]) {
    if (tag.size() < kSlimTagPrefix.size()) return false;
    for (size_t i = 0; i < kSlimTagPrefix.size(); ++i) {
        if (tolower(static_cast<unsigned char>(tag[i])) != kSlimTagPrefix[i]) return false;
    }
    std::string_view rest = tag.substr(kSlimTagPrefix.size());
    size_t pos = 0;
    for (int k = 0; k < 3; ++k) {
        if (pos >= rest.size() || !std::isdigit(static_cast<unsigned char>(rest[pos]))) return false;
        int n = 0;
        while (pos < rest.size() && std::isdigit(static_cast<unsigned char>(rest[pos]))) {
            n = n * 10 + (rest[pos] - '0');
            ++pos;
            if (n > 100000) return false;
        }
        ver[k] = n;
        if (k < 2) {
            if (pos >= rest.size() || rest[pos] != '.') return false;
            ++pos;
        }
    }
    return pos == rest.size();
}

bool IsHigherVersion(const int a[3], const int b[3]) {
    for (int i = 0; i < 3; ++i) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return false;
}

struct ReleaseInfo {
    int version[3] = {0, 0, 0};
    std::string sha256;
    std::wstring downloadUrl;
    uint64_t sizeBytes = 0;
    uint64_t assetUpdatedFt = 0; // GitHub asset updated_at as FILETIME
};

// Local development builds are written after the currently published asset; never
// replace a newer local build with an older Release attachment (avoids self-exit loops).
bool ParseIsoUtcToFileTime(const std::string& s, uint64_t& out) {
    if (s.size() < 19) return false;
    auto digits = [&s](size_t pos, size_t len) -> int {
        if (pos + len > s.size()) return -1;
        int v = 0;
        for (size_t i = 0; i < len; ++i) {
            const unsigned char c = static_cast<unsigned char>(s[pos + i]);
            if (c < '0' || c > '9') return -1;
            v = v * 10 + (c - '0');
        }
        return v;
    };
    SYSTEMTIME st{};
    st.wYear = static_cast<WORD>(digits(0, 4));
    st.wMonth = static_cast<WORD>(digits(5, 2));
    st.wDay = static_cast<WORD>(digits(8, 2));
    st.wHour = static_cast<WORD>(digits(11, 2));
    st.wMinute = static_cast<WORD>(digits(14, 2));
    st.wSecond = static_cast<WORD>(digits(17, 2));
    if (st.wYear < 2000 || st.wMonth < 1 || st.wMonth > 12 || st.wDay < 1 || st.wDay > 31 ||
        st.wHour > 23 || st.wMinute > 59 || st.wSecond > 60) {
        return false;
    }
    FILETIME ft{};
    if (!SystemTimeToFileTime(&st, &ft)) return false;
    out = (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    return out != 0;
}

uint64_t GetFileWriteTimeFt(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
    return (static_cast<uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
           data.ftLastWriteTime.dwLowDateTime;
}

bool HasAllowedDownloadHost(const std::wstring& url) {
    constexpr const wchar_t* kAllowed[] = {
        L"github.com", L"objects.githubusercontent.com",
        L"github-releases.githubusercontent.com", L"release-assets.githubusercontent.com",
        L"media.githubusercontent.com",
    };
    if (!StartsWithIgnoreCase(url, L"https://")) return false;
    const size_t hostStart = 8;
    const size_t slash = url.find_first_of(L"/?", hostStart);
    std::wstring host = ToLowerWide(slash == std::wstring::npos
                                        ? url.substr(hostStart)
                                        : url.substr(hostStart, slash - hostStart));
    if (host.size() > 5 && host.substr(host.size() - 5) == L":443") {
        host.resize(host.size() - 5);
    }
    if (host.find(L':') != std::wstring::npos) return false;
    for (const wchar_t* allowed : kAllowed) {
        if (host == allowed) return true;
    }
    return false;
}

std::wstring ToWideUtf8(std::string_view utf8) {
    if (utf8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), &out[0], n);
    return out;
}

bool ParseReleases(const std::string& json, ReleaseInfo& best) {
    Json j{json, 0};
    j.SkipWs();
    if (j.i >= j.s.size() || j.s[j.i] != '[') return false;
    ++j.i;
    bool found = false;
    for (;;) {
        j.SkipWs();
        if (j.i >= j.s.size()) break;
        if (j.s[j.i] == ']') break;
        const size_t objStart = j.i;
        if (j.s[j.i] != '{' || !j.SkipValue()) break;
        j.SkipWs();
        if (j.i < j.s.size() && j.s[j.i] == ',') ++j.i;

        bool skip = false, flag = false;
        if (j.GetBoolMember(objStart, "draft", flag) && flag) skip = true;
        if (j.GetBoolMember(objStart, "prerelease", flag) && flag) skip = true;
        if (skip) continue;

        std::string tag;
        if (!j.GetStringMember(objStart, "tag_name", tag)) continue;
        int ver[3]{};
        if (!ParseSlimTag(tag, ver)) continue;
        if (found && !IsHigherVersion(ver, best.version)) continue;

        std::string body;
        j.GetStringMember(objStart, "body", body);
        const std::string sha = ExtractSha256FromBody(body);

        size_t assetsPos = std::string::npos;
        if (!j.FindMember(objStart, "assets", assetsPos)) continue;
        if (assetsPos >= j.s.size() || j.s[assetsPos] != '[') continue;

        std::wstring url;
        uint64_t sizeBytes = 0;
        uint64_t updatedFt = 0;
        Json arr{j.s, assetsPos};
        ++arr.i;
        for (;;) {
            arr.SkipWs();
            if (arr.i >= arr.s.size() || arr.s[arr.i] == ']') break;
            const size_t aStart = arr.i;
            if (arr.s[arr.i] != '{' || !arr.SkipValue()) break;
            arr.SkipWs();
            if (arr.i < arr.s.size() && arr.s[arr.i] == ',') ++arr.i;

            std::string name;
            if (!arr.GetStringMember(aStart, "name", name)) continue;
            std::wstring wname = ToWideUtf8(name);
            if (!StartsWithIgnoreCase(wname, kSlimAssetPrefix) ||
                wname.size() < 5 || ToLowerWide(wname.substr(wname.size() - 4)) != L".exe") {
                continue;
            }
            std::string rawUrl;
            if (!arr.GetStringMember(aStart, "browser_download_url", rawUrl)) continue;
            std::wstring wurl = ToWideUtf8(rawUrl);
            if (!HasAllowedDownloadHost(wurl)) continue;
            arr.GetUIntMember(aStart, "size", sizeBytes);
            std::string updatedAt;
            if (arr.GetStringMember(aStart, "updated_at", updatedAt)) {
                ParseIsoUtcToFileTime(updatedAt, updatedFt);
            }
            url = std::move(wurl);
            break;
        }
        if (url.empty()) continue;
        best.version[0] = ver[0];
        best.version[1] = ver[1];
        best.version[2] = ver[2];
        best.sha256 = sha;
        best.downloadUrl = std::move(url);
        best.sizeBytes = sizeBytes;
        best.assetUpdatedFt = updatedFt;
        found = true;
    }
    return found;
}

// --------------------------------------------------------------- WinHTTP GET
struct UrlParts {
    std::wstring host;
    std::wstring path;
};

bool ParseHttpsUrl(const std::wstring& url, UrlParts& out) {
    if (!StartsWithIgnoreCase(url, L"https://")) return false;
    size_t start = 8;
    size_t slash = url.find_first_of(L"/?", start);
    std::wstring host = slash == std::wstring::npos ? url.substr(start) : url.substr(start, slash - start);
    if (host.empty()) return false;
    if (host.size() > 5 && ToLowerWide(host.substr(host.size() - 5)) == L":443") {
        host.resize(host.size() - 5);
    }
    if (host.find(L':') != std::wstring::npos) return false;
    out.host = host;
    out.path = slash == std::wstring::npos ? L"/" : url.substr(slash);
    if (out.path.empty() || out.path[0] != L'/') out.path = L"/" + out.path;
    return true;
}

bool HttpGet(const std::wstring& url, const wchar_t* headers, size_t maxBytes,
             std::string* outText, HANDLE outFile) {
    UrlParts parts{};
    if (!ParseHttpsUrl(url, parts)) return false;

    HINTERNET session = WinHttpOpen(kUserAgent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    DWORD connectTo = kHttpConnectTimeoutMs, sendTo = kHttpSendTimeoutMs, recvTo = kHttpReceiveTimeoutMs;
    WinHttpSetOption(session, WINHTTP_OPTION_CONNECT_TIMEOUT, &connectTo, sizeof(connectTo));
    WinHttpSetOption(session, WINHTTP_OPTION_SEND_TIMEOUT, &sendTo, sizeof(sendTo));
    WinHttpSetOption(session, WINHTTP_OPTION_RECEIVE_TIMEOUT, &recvTo, sizeof(recvTo));

    HINTERNET conn = WinHttpConnect(session, parts.host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!conn) { WinHttpCloseHandle(session); return false; }
    HINTERNET req = WinHttpOpenRequest(conn, L"GET", parts.path.c_str(), nullptr,
                                       WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                       WINHTTP_FLAG_SECURE);
    if (!req) { WinHttpCloseHandle(conn); WinHttpCloseHandle(session); return false; }
    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    bool ok = false;
    if (WinHttpSendRequest(req, headers, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, statusSize = sizeof(status);
        if (WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                                WINHTTP_NO_HEADER_INDEX) && status == 200) {
            ok = true;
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
                if (total + readNow > maxBytes) { ok = false; break; }
                total += readNow;
                if (outFile != INVALID_HANDLE_VALUE && outFile != nullptr) {
                    DWORD written = 0;
                    if (!WriteFile(outFile, buf.data(), readNow, &written, nullptr) || written != readNow) {
                        ok = false;
                        break;
                    }
                } else if (outText) {
                    outText->append(buf.data(), readNow);
                }
            }
        }
    }
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return ok;
}

// ------------------------------------------------- update manifest / Atom feed
std::string TrimAscii(std::string s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool ParseVersionString(const std::string& raw, int ver[3]) {
    std::string s = TrimAscii(raw);
    const std::string lower = ToLowerAscii(s);
    if (lower.rfind("slim-v", 0) == 0) s = s.substr(6);
    else if (lower.rfind("slim-", 0) == 0) s = s.substr(5);
    else if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s = s.substr(1);
    return ParseSlimTag("slim-v" + s, ver);
}

std::string NormalizeSha256Hex(const std::string& raw) {
    const std::string s = ToLowerAscii(TrimAscii(raw));
    if (s.size() != 64) return {};
    for (char c : s) {
        if (!IsHex(c)) return {};
    }
    return s;
}

bool ParseManifestJson(const std::string& json, ReleaseInfo& out) {
    Json j{json, 0};
    j.SkipWs();
    if (j.i >= j.s.size() || j.s[j.i] != '{') return false;
    const size_t obj = j.i;

    std::string verText;
    if (!j.GetStringMember(obj, "version", verText)) {
        if (!j.GetStringMember(obj, "tag", verText) &&
            !j.GetStringMember(obj, "tag_name", verText)) {
            return false;
        }
    }
    int ver[3]{};
    if (!ParseVersionString(verText, ver)) return false;

    std::string shaRaw;
    if (!j.GetStringMember(obj, "sha256", shaRaw) &&
        !j.GetStringMember(obj, "sha_256", shaRaw)) {
        return false;
    }
    const std::string sha = NormalizeSha256Hex(shaRaw);
    if (sha.empty()) return false;

    std::string urlText;
    if (!j.GetStringMember(obj, "downloadUrl", urlText) &&
        !j.GetStringMember(obj, "download_url", urlText) &&
        !j.GetStringMember(obj, "url", urlText) &&
        !j.GetStringMember(obj, "assetUrl", urlText) &&
        !j.GetStringMember(obj, "asset_url", urlText)) {
        return false;
    }
    const std::wstring downloadUrl = ToWideUtf8(urlText);
    UrlParts parts{};
    if (!ParseHttpsUrl(downloadUrl, parts)) return false;

    uint64_t sizeBytes = 0;
    if (!j.GetUIntMember(obj, "size", sizeBytes)) {
        if (!j.GetUIntMember(obj, "sizeBytes", sizeBytes)) {
            j.GetUIntMember(obj, "size_bytes", sizeBytes);
        }
    }
    uint64_t updatedFt = 0;
    std::string updatedText;
    if (j.GetStringMember(obj, "updatedAt", updatedText) ||
        j.GetStringMember(obj, "updated_at", updatedText) ||
        j.GetStringMember(obj, "updated", updatedText)) {
        ParseIsoUtcToFileTime(updatedText, updatedFt);
    }

    out = ReleaseInfo{};
    out.version[0] = ver[0];
    out.version[1] = ver[1];
    out.version[2] = ver[2];
    out.sha256 = sha;
    out.downloadUrl = downloadUrl;
    out.sizeBytes = sizeBytes;
    out.assetUpdatedFt = updatedFt;
    return true;
}

std::string DecodeXmlEntities(std::string s) {
    struct Pair { const char* from; const char* to; };
    static constexpr Pair kPairs[] = {
        {"&amp;", "&"}, {"&quot;", "\""}, {"&lt;", "<"}, {"&gt;", ">"}, {"&#39;", "'"},
    };
    for (const auto& p : kPairs) {
        size_t pos = 0;
        const size_t fl = std::strlen(p.from), tl = std::strlen(p.to);
        while ((pos = s.find(p.from, pos)) != std::string::npos) {
            s.replace(pos, fl, p.to, tl);
            pos += tl;
        }
    }
    return s;
}

struct AtomReleaseEntry {
    int version[3] = {0, 0, 0};
    std::string updated;
    bool valid = false;
};

bool ParseAtomRelease(const std::string& xml, AtomReleaseEntry& best) {
    size_t pos = 0;
    while ((pos = xml.find("<entry", pos)) != std::string::npos) {
        const size_t openEnd = xml.find('>', pos);
        const size_t close = xml.find("</entry>", openEnd == std::string::npos ? pos : openEnd);
        if (openEnd == std::string::npos || close == std::string::npos) break;
        const std::string entry = xml.substr(openEnd + 1, close - openEnd - 1);
        pos = close + 8;

        std::string tag;
        const size_t tagPos = entry.find("/releases/tag/");
        if (tagPos != std::string::npos) {
            size_t begin = tagPos + 14;
            size_t end = begin;
            while (end < entry.size() && entry[end] != '"' && entry[end] != '<' &&
                   entry[end] != '?' && entry[end] != '&' && entry[end] != '/') {
                ++end;
            }
            tag = DecodeXmlEntities(entry.substr(begin, end - begin));
        }
        int ver[3]{};
        if (tag.empty() || !ParseSlimTag(tag, ver)) continue;
        if (best.valid && !IsHigherVersion(ver, best.version)) continue;

        std::string updated;
        const size_t upPos = entry.find("<updated>");
        if (upPos != std::string::npos) {
            const size_t vs = upPos + 9;
            const size_t ve = entry.find("</updated>", vs);
            if (ve != std::string::npos) updated = entry.substr(vs, ve - vs);
        }
        for (int k = 0; k < 3; ++k) best.version[k] = ver[k];
        best.updated = updated;
        best.valid = true;
    }
    return best.valid;
}

std::string FindSha256Near(const std::string& html, size_t from) {
    const size_t end = std::min(html.size(), from + 16000);
    const std::string_view view(html.data() + from, end - from);
    const std::string lower = ToLowerAscii(std::string(view));
    const size_t p = lower.find("sha256:");
    if (p == std::string::npos) return {};
    for (size_t i = p + 7; i < lower.size(); ++i) {
        if (i + 64 > lower.size()) break;
        if (!IsHex(lower[i])) continue;
        if (i > p + 7 && IsHex(lower[i - 1])) continue;
        bool allHex = true;
        for (size_t j = 0; j < 64; ++j) {
            if (!IsHex(lower[i + j])) { allHex = false; break; }
        }
        if (allHex) return lower.substr(i, 64);
    }
    return {};
}

bool ParseExpandedAssetsHtml(const std::string& html, const int ver[3], uint64_t fallbackUpdatedFt,
                             ReleaseInfo& out) {
    size_t pos = 0;
    while ((pos = html.find("href=\"", pos)) != std::string::npos) {
        const size_t hs = pos + 6;
        const size_t he = html.find('"', hs);
        if (he == std::string::npos) break;
        const std::string href = DecodeXmlEntities(html.substr(hs, he - hs));
        const size_t nextPos = he + 1;
        pos = nextPos;
        if (href.find("/releases/download/") == std::string::npos) continue;
        const size_t slash = href.rfind('/');
        if (slash == std::string::npos) continue;
        const std::wstring wname = ToWideUtf8(href.substr(slash + 1));
        if (wname.size() < 5 || !StartsWithIgnoreCase(wname, kSlimAssetPrefix) ||
            ToLowerWide(wname.substr(wname.size() - 4)) != L".exe") {
            continue;
        }
        const std::wstring whref = ToWideUtf8(href);
        const std::wstring wurl = StartsWithIgnoreCase(whref, L"https://")
            ? whref : (std::wstring(L"https://github.com") + whref);
        if (!HasAllowedDownloadHost(wurl)) continue;

        const std::string sha = FindSha256Near(html, he);
        if (sha.empty()) continue;

        uint64_t updatedFt = 0;
        const size_t dt = html.find("datetime=\"", nextPos);
        if (dt != std::string::npos && dt < nextPos + 12000) {
            const size_t vs = dt + 10;
            const size_t ve = html.find('"', vs);
            if (ve != std::string::npos) {
                ParseIsoUtcToFileTime(html.substr(vs, ve - vs), updatedFt);
            }
        }
        if (updatedFt == 0) updatedFt = fallbackUpdatedFt;

        out = ReleaseInfo{};
        for (int k = 0; k < 3; ++k) out.version[k] = ver[k];
        out.sha256 = sha;
        out.downloadUrl = wurl;
        out.assetUpdatedFt = updatedFt;
        return true;
    }
    return false;
}

bool ResolveManifestUrl(const std::wstring& url, ReleaseInfo& out) {
    UrlParts parts{};
    if (url.empty() || !ParseHttpsUrl(url, parts)) {
        slim::diag::Log(L"UPDATE", L"custom manifest URL is not a valid HTTPS URL");
        return false;
    }
    std::string body;
    if (!HttpGet(url, L"User-Agent: NRFW-Slim-Updater/1.0\r\nAccept: application/json\r\nCache-Control: no-cache\r\n",
                 kMaxManifestBytes, &body, nullptr)) {
        slim::diag::Log(L"UPDATE", L"custom manifest fetch failed: %ls", url.c_str());
        return false;
    }
    if (!ParseManifestJson(body, out)) {
        slim::diag::Log(L"UPDATE", L"custom manifest JSON invalid: %ls", url.c_str());
        return false;
    }
    slim::diag::Log(L"UPDATE", L"custom manifest ok: v%d.%d.%d sha=%hs", out.version[0], out.version[1],
                    out.version[2], out.sha256.c_str());
    return true;
}

bool ResolveAtomRelease(ReleaseInfo& out) {
    std::string xml;
    if (!HttpGet(kAtomUrl, L"User-Agent: NRFW-Slim-Updater/1.0\r\nAccept: application/atom+xml\r\nCache-Control: no-cache\r\n",
                 kMaxAtomBytes, &xml, nullptr)) {
        slim::diag::Log(L"UPDATE", L"GitHub Atom feed fetch failed");
        return false;
    }
    AtomReleaseEntry best{};
    if (!ParseAtomRelease(xml, best)) {
        slim::diag::Log(L"UPDATE", L"GitHub Atom feed has no slim-v* release");
        return false;
    }
    const std::wstring tag = L"slim-v" + std::to_wstring(best.version[0]) + L"." +
                             std::to_wstring(best.version[1]) + L"." +
                             std::to_wstring(best.version[2]);
    std::string html;
    if (!HttpGet(std::wstring(kExpandedAssetsBase) + tag,
                 L"User-Agent: NRFW-Slim-Updater/1.0\r\nAccept: text/html\r\nCache-Control: no-cache\r\n",
                 kMaxExpandedBytes, &html, nullptr)) {
        slim::diag::Log(L"UPDATE", L"release asset page fetch failed: %ls", tag.c_str());
        return false;
    }
    uint64_t fallbackUpdatedFt = 0;
    ParseIsoUtcToFileTime(best.updated, fallbackUpdatedFt);
    if (!ParseExpandedAssetsHtml(html, best.version, fallbackUpdatedFt, out)) {
        slim::diag::Log(L"UPDATE", L"release asset page has no valid slim EXE digest: %ls", tag.c_str());
        return false;
    }
    slim::diag::Log(L"UPDATE", L"GitHub Atom release ok: v%d.%d.%d sha=%hs", out.version[0], out.version[1],
                    out.version[2], out.sha256.c_str());
    return true;
}

bool ResolveUpdateRelease(ReleaseInfo& out) {
    if (!g_manifestUrl.empty() && ResolveManifestUrl(g_manifestUrl, out)) return true;
    if (!g_manifestUrl.empty()) {
        slim::diag::Log(L"UPDATE", L"falling back to GitHub Releases Atom feed");
    }
    return ResolveAtomRelease(out);
}

// ------------------------------------------------------- self replace + restart
std::string WideToAnsi(const std::wstring& s) {
    const int n = WideCharToMultiByte(CP_ACP, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n - 1), '\0');
    WideCharToMultiByte(CP_ACP, 0, s.c_str(), -1, &out[0], n, nullptr, nullptr);
    return out;
}

std::wstring PreferShortPath(const std::wstring& path) {
    wchar_t buf[MAX_PATH * 2]{};
    const DWORD n = GetShortPathNameW(path.c_str(), buf, static_cast<DWORD>(MAX_PATH * 2));
    return (n > 0 && n < MAX_PATH * 2) ? std::wstring(buf, n) : path;
}

bool LaunchReplacementHelper(const std::wstring& exePath, const std::wstring& downloadedPath,
                             DWORD ownerPid) {
    // Unique temp script name (GetTempFileNameW creates the file atomically, so
    // a pre-existing/symlinked script at a predictable path cannot be used).
    wchar_t tmpName[MAX_PATH + 1]{};
    const std::wstring tempDir = GetTempDir();
    if (tempDir.empty() || GetTempFileNameW(tempDir.c_str(), L"NRF", 0, tmpName) == 0) return false;
    DeleteFileW(tmpName); // reuse the unique stem with a .cmd extension
    const std::wstring cmdPath = std::wstring(tmpName) + L".cmd";

    const std::string exeAnsi = WideToAnsi(PreferShortPath(exePath));
    const std::string srcAnsi = WideToAnsi(PreferShortPath(downloadedPath));
    if (exeAnsi.empty() || srcAnsi.empty() || exeAnsi.find('"') != std::string::npos ||
        srcAnsi.find('"') != std::string::npos) return false;
    std::string text = "@echo off\r\nsetlocal\r\n:check\r\nset \"alive=\"\r\n";
    text += "for /f \"tokens=2 delims=,\" %%A in ('tasklist /FI \"PID eq " +
            std::to_string(ownerPid) + "\" /FO CSV /NH 2^>nul') do set \"alive=%%~A\"\r\n";
    text += "if \"%alive%\"==\"" + std::to_string(ownerPid) + "\" (\r\n";
    text += "  ping -n 2 127.0.0.1 >nul 2>&1\r\n  goto check\r\n)\r\n";
    text += "move /Y \"" + srcAnsi + "\" \"" + exeAnsi + "\" >nul 2>&1\r\n";
    text += "if errorlevel 1 goto done\r\n";
    text += "start \"\" \"" + exeAnsi + "\"\r\n";
    text += ":done\r\ndel \"%~f0\" >nul 2>&1\r\n";

    HANDLE file = CreateFileW(cmdPath.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool wrote = WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
                       written == text.size();
    CloseHandle(file);
    if (!wrote) {
        DeleteFileW(cmdPath.c_str());
        return false;
    }

    const std::wstring cmdLine = L"cmd.exe /c \"" + cmdPath + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    BOOL created = CreateProcessW(nullptr, const_cast<LPWSTR>(cmdLine.c_str()), nullptr, nullptr,
                                  FALSE, CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, nullptr,
                                  &si, &pi);
    if (!created) {
        DeleteFileW(cmdPath.c_str());
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool HasPeHeader(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    char magic[2]{};
    DWORD readNow = 0;
    const bool ok = ReadFile(file, magic, 2, &readNow, nullptr) && readNow == 2 &&
                    magic[0] == 'M' && magic[1] == 'Z';
    CloseHandle(file);
    return ok;
}

void CleanupStaleTempFiles(const std::wstring& exeDir) {
    const std::wstring pattern = JoinPath(exeDir, L"~slim_update_*.tmp");
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            DeleteFileW(JoinPath(exeDir, fd.cFileName).c_str());
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

bool ProbeSelfReplaceCapability() {
    const std::wstring exePath = GetOwnExePath();
    if (exePath.empty()) return false;
    const DWORD attrs = GetFileAttributesW(exePath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_READONLY)) return false;
    const std::wstring exeDir = DirectoryOf(exePath);
    if (exeDir.empty()) return false;
    const std::wstring probePath = JoinPath(
        exeDir, L".slim_write_probe_" + std::to_wstring(GetCurrentProcessId()) + L".tmp");
    HANDLE probe = CreateFileW(probePath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (probe == INVALID_HANDLE_VALUE) return false;
    CloseHandle(probe);
    return true;
}

void RunUpdateCheck() {
    const std::wstring exePath = GetOwnExePath();
    if (exePath.empty()) return;
    const std::wstring exeDir = DirectoryOf(exePath);
    CleanupStaleTempFiles(exeDir);

    SetStatus(AutoUpdatePhase::Checking, L"检查更新中…");
    ReleaseInfo rel{};
    if (!ResolveUpdateRelease(rel) || rel.sha256.size() != 64 || rel.downloadUrl.empty()) {
        g_lastCheckFailed.store(true);
        SetStatus(AutoUpdatePhase::Failed, L"更新检查失败", true);
        return;
    }

    std::string localSha;
    if (!ComputeFileSha256(exePath, localSha)) {
        g_lastCheckFailed.store(true);
        SetStatus(AutoUpdatePhase::Failed, L"校验当前程序失败", true);
        return;
    }
    if (localSha == rel.sha256) {
        g_lastCheckFailed.store(false);
        slim::diag::Log(L"UPDATE", L"already up to date (v%d.%d.%d)", rel.version[0], rel.version[1],
                        rel.version[2]);
        SetStatus(AutoUpdatePhase::Idle, {});
        return;
    }
    const uint64_t localWrittenFt = GetFileWriteTimeFt(exePath);
    if (rel.assetUpdatedFt != 0 && localWrittenFt != 0 && localWrittenFt > rel.assetUpdatedFt) {
        // Newer local/dev build than the published attachment: keep running this build.
        g_lastCheckFailed.store(false);
        slim::diag::Log(L"UPDATE", L"local build is newer than v%d.%d.%d, skipping update", rel.version[0],
                        rel.version[1], rel.version[2]);
        SetStatus(AutoUpdatePhase::Idle, {});
        return;
    }

    SetStatus(AutoUpdatePhase::Downloading, L"发现新版，正在更新…");
    const DWORD pid = GetCurrentProcessId();
    std::wstring newPath = JoinPath(exeDir, L"~slim_update_" + std::to_wstring(pid) + L".tmp");
    HANDLE file = CreateFileW(newPath.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        newPath = JoinPath(GetTempDir(), L"~slim_update_" + std::to_wstring(pid) + L".tmp");
        file = CreateFileW(newPath.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    if (file == INVALID_HANDLE_VALUE) {
        g_lastCheckFailed.store(true);
        SetStatus(AutoUpdatePhase::Failed, L"无法写入更新文件", true);
        return;
    }
    const bool downloaded = HttpGet(rel.downloadUrl,
                                    L"User-Agent: NRFW-Slim-Updater/1.0\r\nCache-Control: no-cache\r\n",
                                    kMaxAssetBytes, nullptr, file);
    CloseHandle(file);
    if (!downloaded) {
        DeleteFileW(newPath.c_str());
        g_lastCheckFailed.store(true);
        slim::diag::Log(L"UPDATE", L"download failed: %ls", rel.downloadUrl.c_str());
        SetStatus(AutoUpdatePhase::Failed, L"下载更新失败", true);
        return;
    }
    HANDLE check = CreateFileW(newPath.c_str(), 0, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    LARGE_INTEGER fileSize{};
    const bool sizeOk = check != INVALID_HANDLE_VALUE && GetFileSizeEx(check, &fileSize);
    if (check != INVALID_HANDLE_VALUE) CloseHandle(check);
    if (!sizeOk || (rel.sizeBytes > 0 && static_cast<uint64_t>(fileSize.QuadPart) != rel.sizeBytes) ||
        fileSize.QuadPart < 1024 || !HasPeHeader(newPath)) {
        DeleteFileW(newPath.c_str());
        g_lastCheckFailed.store(true);
        SetStatus(AutoUpdatePhase::Failed, L"更新文件校验失败", true);
        return;
    }
    std::string newSha;
    if (!ComputeFileSha256(newPath, newSha) || newSha != rel.sha256) {
        DeleteFileW(newPath.c_str());
        g_lastCheckFailed.store(true);
        slim::diag::Log(L"UPDATE", L"downloaded SHA-256 mismatch, update rejected");
        SetStatus(AutoUpdatePhase::Failed, L"更新文件哈希不匹配", true);
        return;
    }

    if (!LaunchReplacementHelper(exePath, newPath, pid)) {
        DeleteFileW(newPath.c_str());
        g_lastCheckFailed.store(true);
        SetStatus(AutoUpdatePhase::Failed, L"无法启动更新重启", true);
        return;
    }
    g_lastCheckFailed.store(false);
    SetStatus(AutoUpdatePhase::Restarting, L"更新完成，正在重启…");
    if (g_ownerHwnd) PostMessageW(g_ownerHwnd, WM_QUIT, 0, 0);
}

DWORD WINAPI WorkerThreadProc(LPVOID) {
    g_lastCheckMs.store(GetTickCount64());
    RunUpdateCheck();
    g_busy.store(false);
    return 0;
}

void EnsureWorker() {
    bool expected = false;
    if (!g_busy.compare_exchange_strong(expected, true)) return;
    HANDLE thread = CreateThread(nullptr, 0, WorkerThreadProc, nullptr, 0, nullptr);
    if (!thread) {
        g_busy.store(false);
        return;
    }
    CloseHandle(thread);
}

} // namespace

void AutoUpdateStart(HWND ownerHwnd, const std::wstring& manifestUrl) {
    g_ownerHwnd = ownerHwnd;
    g_manifestUrl = manifestUrl;
    bool expected = false;
    if (!g_initialized.compare_exchange_strong(expected, true)) return;
    EnsureWorker();
}

void AutoUpdateRequestCheck() {
    if (!g_initialized.load()) return;
    const ULONGLONG now = GetTickCount64();
    if (g_busy.load()) return;
    if (now - g_lastCheckMs.load() < kCheckIntervalMs) {
        ClearStatusIfStale();
        return;
    }
    EnsureWorker();
}

AutoUpdateStatus AutoUpdateGetStatus() {
    std::lock_guard<std::mutex> lock(g_statusMutex);
    return g_status;
}

bool AutoUpdateCanSelfReplace() {
    static const bool can = ProbeSelfReplaceCapability();
    return can;
}

bool AutoUpdateLastCheckFailed() {
    return g_lastCheckFailed.load();
}

} // namespace nrfw::slim
