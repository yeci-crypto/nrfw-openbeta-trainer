// ============================================================================
// Copyright (c) 2026 MoonKnight (Venompool888 / venompool). All Rights Reserved.
// NON-COMMERCIAL ATTRIBUTION LICENSE - 100% FREE / NOT FOR SALE.
// ============================================================================
#include "slim_diag.hpp"

#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <exception>
#include <signal.h>
#include <string>
#include <utility>
#include <vector>

#ifndef NRFW_BUILD_GIT_SHA
#define NRFW_BUILD_GIT_SHA "dev"
#endif

namespace nrfw::slim::diag {
namespace {

constexpr const wchar_t* kVersion = L"0.6.1-slim";
constexpr int kMaxSessionLogs = 10;
constexpr int kRingSlots = 96;
constexpr int kRingLineChars = 384;

CRITICAL_SECTION g_lock{};
bool g_lockReady = false;
HANDLE g_logFile = INVALID_HANDLE_VALUE;
bool g_initialized = false;

wchar_t g_baseDir[MAX_PATH]{};
wchar_t g_logsDir[MAX_PATH]{};
wchar_t g_sessionId[32]{};
wchar_t g_logPath[MAX_PATH]{};
wchar_t g_markerPath[MAX_PATH]{};

wchar_t g_pendingPath[MAX_PATH]{};
bool g_pendingActive = false;
bool g_newAbnormal = false;
struct PendingInfo {
    std::wstring session;
    std::wstring logPath;
    std::wstring started;
    std::wstring version;
    std::wstring commit;
    std::wstring zipPath;
} g_pending;

// Crash-safe copy of recent lines; written without heap allocation.
wchar_t g_ring[kRingSlots][kRingLineChars]{};
int g_ringNext = 0;
int g_ringCount = 0;

void JoinPath(wchar_t* out, size_t outCount, const wchar_t* dir, const wchar_t* name) {
    _snwprintf_s(out, outCount, _TRUNCATE, L"%ls\\%ls", dir, name);
}

bool EnsureDir(const wchar_t* path) {
    if (CreateDirectoryW(path, nullptr)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

void FormatLocalTime(wchar_t* out, size_t outCount, bool compact, bool withMillis) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    if (compact) {
        _snwprintf_s(out, outCount, _TRUNCATE, L"%04u%02u%02u_%02u%02u%02u",
                     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    } else if (withMillis) {
        _snwprintf_s(out, outCount, _TRUNCATE, L"%04u-%02u-%02u %02u:%02u:%02u.%03u",
                     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    } else {
        _snwprintf_s(out, outCount, _TRUNCATE, L"%04u-%02u-%02u %02u:%02u:%02u",
                     st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    }
}

bool ReadWholeText(const wchar_t* path, std::wstring& out) {
    out.clear();
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER li{};
    if (!GetFileSizeEx(f, &li) || li.QuadPart <= 0 || li.QuadPart > 4 * 1024 * 1024) {
        CloseHandle(f);
        return false;
    }
    std::string bytes(static_cast<size_t>(li.QuadPart), '\0');
    DWORD got = 0;
    const BOOL ok = ReadFile(f, bytes.data(), static_cast<DWORD>(bytes.size()), &got, nullptr);
    CloseHandle(f);
    if (!ok || got == 0) return false;
    if (got >= 2 && (unsigned char)bytes[0] == 0xFF && (unsigned char)bytes[1] == 0xFE) {
        out.assign(reinterpret_cast<const wchar_t*>(bytes.data() + 2), (got - 2) / sizeof(wchar_t));
    } else if (got >= 2 && bytes[0] != 0 && bytes[1] == 0) {
        out.assign(reinterpret_cast<const wchar_t*>(bytes.data()), got / sizeof(wchar_t));
    } else {
        // UTF-8 fallback
        int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(got), nullptr, 0);
        if (n > 0) {
            out.resize(static_cast<size_t>(n));
            MultiByteToWideChar(CP_UTF8, 0, bytes.data(), static_cast<int>(got), out.data(), n);
        }
    }
    return true;
}

bool WriteTextFile(const wchar_t* path, const std::wstring& text) {
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    const wchar_t bom = 0xFEFF;
    DWORD written = 0;
    WriteFile(f, &bom, sizeof(bom), &written, nullptr);
    const DWORD bytes = static_cast<DWORD>(text.size() * sizeof(wchar_t));
    if (bytes > 0) WriteFile(f, text.data(), bytes, &written, nullptr);
    CloseHandle(f);
    return true;
}

std::wstring GetLineValue(const std::wstring& text, const wchar_t* key) {
    const std::wstring needle = std::wstring(key) + L"=";
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find(L'\n', pos);
        if (end == std::wstring::npos) end = text.size();
        std::wstring line = text.substr(pos, end - pos);
        while (!line.empty() && (line.back() == L'\r' || line.back() == L' ')) line.pop_back();
        if (line.rfind(needle, 0) == 0) return line.substr(needle.size());
        pos = end + 1;
    }
    return std::wstring();
}

std::string ToUtf8(const std::wstring& s) {
    if (s.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

void SavePending(const PendingInfo& p) {
    if (!g_pendingPath[0]) return;
    wchar_t text[4096]{};
    _snwprintf_s(text, 4096, _TRUNCATE,
                 L"session=%ls\r\nstarted=%ls\r\nlog=%ls\r\nversion=%ls\r\ncommit=%ls\r\nzip=%ls\r\n",
                 p.session.c_str(), p.started.c_str(), p.logPath.c_str(), p.version.c_str(),
                 p.commit.c_str(), p.zipPath.c_str());
    WriteTextFile(g_pendingPath, text);
}

void RotateOldLogs() {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW fd{};
    wchar_t pattern[MAX_PATH]{};
    JoinPath(pattern, MAX_PATH, g_logsDir, L"session_*.log");
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.emplace_back(fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    // session_YYYYMMDD_HHMMSS.log sorts chronologically by name.
    if (names.size() <= static_cast<size_t>(kMaxSessionLogs)) return;
    // Newest is created later; keep the most recent (kMaxSessionLogs). Sort ascending.
    for (size_t i = 0; i < names.size(); ++i) {
        for (size_t j = i + 1; j < names.size(); ++j) {
            if (names[j] < names[i]) std::swap(names[i], names[j]);
        }
    }
    const size_t removeCount = names.size() - static_cast<size_t>(kMaxSessionLogs);
    for (size_t i = 0; i < removeCount; ++i) {
        wchar_t p[MAX_PATH]{};
        JoinPath(p, MAX_PATH, g_logsDir, names[i].c_str());
        DeleteFileW(p);
    }
}

// ------------------------------------------------------------------ crash report
void WriteW(HANDLE f, const wchar_t* text) {
    if (!f || f == INVALID_HANDLE_VALUE || !text) return;
    DWORD written = 0;
    WriteFile(f, text, static_cast<DWORD>(wcslen(text) * sizeof(wchar_t)), &written, nullptr);
}

void DescribeAddress(const void* addr, wchar_t* out, size_t outCount) {
    if (!addr) {
        _snwprintf_s(out, outCount, _TRUNCATE, L"0x0");
        return;
    }
    HMODULE mod = nullptr;
    wchar_t modName[MAX_PATH]{};
    const DWORD_PTR a = reinterpret_cast<DWORD_PTR>(addr);
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(a), &mod) && mod) {
        GetModuleFileNameW(mod, modName, MAX_PATH);
        const wchar_t* baseName = wcsrchr(modName, L'\\');
        baseName = baseName ? baseName + 1 : modName;
        const DWORD_PTR rva = a - reinterpret_cast<DWORD_PTR>(mod);
        _snwprintf_s(out, outCount, _TRUNCATE, L"0x%012llX (%ls+0x%llX)",
                     static_cast<unsigned long long>(a), baseName, static_cast<unsigned long long>(rva));
    } else {
        _snwprintf_s(out, outCount, _TRUNCATE, L"0x%012llX", static_cast<unsigned long long>(a));
    }
}

void WriteMiniDump(const wchar_t* dmpPath, EXCEPTION_POINTERS* ep) {
    HMODULE dbg = LoadLibraryW(L"dbghelp.dll");
    if (!dbg) return;
    using MiniDumpWriteDumpFn = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, int, void*, void*, void*);
    auto fn = reinterpret_cast<MiniDumpWriteDumpFn>(
        reinterpret_cast<void*>(GetProcAddress(dbg, "MiniDumpWriteDump")));
    if (!fn) {
        FreeLibrary(dbg);
        return;
    }
    HANDLE f = CreateFileW(dmpPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        // MINIDUMP_EXCEPTION_INFORMATION layout (dbghelp.h)
        struct MDEI {
            DWORD ThreadId;
            EXCEPTION_POINTERS* ExceptionPointers;
            BOOL ClientPointers;
        };
        MDEI info{GetCurrentThreadId(), ep, FALSE};
        constexpr int kMiniDumpNormal = 0x00000000;
        constexpr int kMiniDumpWithThreadInfo = 0x00001000;
        fn(GetCurrentProcess(), GetCurrentProcessId(), f, kMiniDumpNormal | kMiniDumpWithThreadInfo,
           ep ? &info : nullptr, nullptr, nullptr);
        CloseHandle(f);
    }
    FreeLibrary(dbg);
}

// Async-signal-ish safe path: avoids heap allocation, uses TryEnterCriticalSection.
void WriteFaultReport(EXCEPTION_POINTERS* ep, const wchar_t* reason) {
    wchar_t crashPath[MAX_PATH]{};
    wchar_t name[64]{};
    _snwprintf_s(name, 64, _TRUNCATE, L"crash_%ls.txt", g_sessionId[0] ? g_sessionId : L"unknown");
    JoinPath(crashPath, MAX_PATH, g_logsDir[0] ? g_logsDir : L".", name);
    HANDLE f = CreateFileW(crashPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    const wchar_t bom = 0xFEFF;
    DWORD wr = 0;
    WriteFile(f, &bom, sizeof(bom), &wr, nullptr);

    wchar_t buf[1024]{};
    wchar_t ts[64]{};
    FormatLocalTime(ts, 64, false, true);
    _snwprintf_s(buf, 1024, _TRUNCATE,
                 L"NRFW Slim trainer crash report\r\n"
                 L"reason: %ls\r\ntime: %ls\r\nsession: %ls\r\n"
                 L"pid: %lu  tid: %lu\r\nversion: %ls  commit: %hs\r\n",
                 reason ? reason : L"unknown", ts, g_sessionId, GetCurrentProcessId(), GetCurrentThreadId(),
                 kVersion, NRFW_BUILD_GIT_SHA);
    WriteW(f, buf);

    if (ep && ep->ExceptionRecord) {
        const auto* er = ep->ExceptionRecord;
        wchar_t cmd[160]{};
        DescribeAddress(er->ExceptionAddress, cmd, 160);
        _snwprintf_s(buf, 1024, _TRUNCATE,
                     L"exception: code=0x%08lX flags=0x%08lX address=%ls\r\n"
                     L"module base: 0x%012llX\r\n",
                     static_cast<unsigned long>(er->ExceptionCode),
                     static_cast<unsigned long>(er->ExceptionFlags), cmd,
                     static_cast<unsigned long long>(reinterpret_cast<DWORD_PTR>(GetModuleHandleW(nullptr))));
        WriteW(f, buf);
        if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2) {
            _snwprintf_s(buf, 1024, _TRUNCATE, L"access violation: %ls address=0x%012llX\r\n",
                         er->ExceptionInformation[0] == 0 ? L"read" : (er->ExceptionInformation[0] == 1 ? L"write" : L"execute"),
                         static_cast<unsigned long long>(er->ExceptionInformation[1]));
            WriteW(f, buf);
        }
    }
    if (ep && ep->ContextRecord) {
        const CONTEXT* c = ep->ContextRecord;
#if defined(_M_X64) || defined(__x86_64__)
        _snwprintf_s(buf, 1024, _TRUNCATE,
                     L"regs: RAX=0x%016llX RBX=0x%016llX RCX=0x%016llX RDX=0x%016llX\r\n"
                     L"      RSI=0x%016llX RDI=0x%016llX RBP=0x%016llX RSP=0x%016llX\r\n"
                     L"      R8=0x%016llX R9=0x%016llX R10=0x%016llX R11=0x%016llX\r\n"
                     L"      R12=0x%016llX R13=0x%016llX R14=0x%016llX R15=0x%016llX RIP=0x%016llX\r\n",
                     (unsigned long long)c->Rax, (unsigned long long)c->Rbx, (unsigned long long)c->Rcx,
                     (unsigned long long)c->Rdx, (unsigned long long)c->Rsi, (unsigned long long)c->Rdi,
                     (unsigned long long)c->Rbp, (unsigned long long)c->Rsp, (unsigned long long)c->R8,
                     (unsigned long long)c->R9, (unsigned long long)c->R10, (unsigned long long)c->R11,
                     (unsigned long long)c->R12, (unsigned long long)c->R13, (unsigned long long)c->R14,
                     (unsigned long long)c->R15, (unsigned long long)c->Rip);
        WriteW(f, buf);
#endif
    }
    // Stack walk (may be partial when called from non-crash contexts).
    void* frames[64]{};
    const USHORT frameCount = CaptureStackBackTrace(0, 64, frames, nullptr);
    WriteW(f, L"stack:\r\n");
    for (USHORT i = 0; i < frameCount; ++i) {
        wchar_t desc[512]{};
        DescribeAddress(frames[i], desc, 512);
        _snwprintf_s(buf, 1024, _TRUNCATE, L"  #%02u %ls\r\n", i, desc);
        WriteW(f, buf);
    }
    // Recent log ring.
    WriteW(f, L"recent log:\r\n");
    if (g_lockReady && TryEnterCriticalSection(&g_lock)) {
        const int total = g_ringCount;
        const int first = (g_ringNext - total + kRingSlots) % kRingSlots;
        for (int i = 0; i < total; ++i) {
            const wchar_t* line = g_ring[(first + i) % kRingSlots];
            WriteW(f, L"  ");
            WriteW(f, line);
        }
        LeaveCriticalSection(&g_lock);
    }
    CloseHandle(f);
    // Best-effort minidump next to the text report.
    wchar_t dmpName[64]{};
    _snwprintf_s(dmpName, 64, _TRUNCATE, L"crash_%ls.dmp", g_sessionId[0] ? g_sessionId : L"unknown");
    wchar_t dmpPath[MAX_PATH]{};
    JoinPath(dmpPath, MAX_PATH, g_logsDir[0] ? g_logsDir : L".", dmpName);
    WriteMiniDump(dmpPath, ep);
}

volatile LONG g_faultWritten = 0;

LONG CALLBACK VectoredHandler(PEXCEPTION_POINTERS ep) {
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    // Only capture fatal hardware-style faults; benign first-chance signals pass through.
    const bool fatal = code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_STACK_OVERFLOW ||
                       code == EXCEPTION_ILLEGAL_INSTRUCTION || code == EXCEPTION_PRIV_INSTRUCTION ||
                       code == EXCEPTION_INT_DIVIDE_BY_ZERO || code == EXCEPTION_ARRAY_BOUNDS_EXCEEDED ||
                       code == EXCEPTION_IN_PAGE_ERROR;
    if (!fatal) return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedExchange(&g_faultWritten, 1) != 0) return EXCEPTION_CONTINUE_SEARCH;
    wchar_t reason[96]{};
    _snwprintf_s(reason, 96, _TRUNCATE, L"FatalException 0x%08lX", static_cast<unsigned long>(code));
    WriteFaultReport(ep, reason);
    return EXCEPTION_CONTINUE_SEARCH; // let the OS/CRT finish terminating the process
}

LONG CALLBACK UnhandledFilter(EXCEPTION_POINTERS* ep) {
    if (InterlockedExchange(&g_faultWritten, 1) == 0) {
        wchar_t reason[96]{};
        _snwprintf_s(reason, 96, _TRUNCATE, L"UnhandledException 0x%08lX",
                     ep && ep->ExceptionRecord ? static_cast<unsigned long>(ep->ExceptionRecord->ExceptionCode) : 0UL);
        WriteFaultReport(ep, reason);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

void OnTerminate() {
    if (InterlockedExchange(&g_faultWritten, 1) == 0) WriteFaultReport(nullptr, L"std::terminate");
    TerminateProcess(GetCurrentProcess(), 3);
}

void OnPureCall() {
    if (InterlockedExchange(&g_faultWritten, 1) == 0) WriteFaultReport(nullptr, L"pure virtual call");
    TerminateProcess(GetCurrentProcess(), 3);
}

void OnInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned int, uintptr_t) {
    if (InterlockedExchange(&g_faultWritten, 1) == 0) WriteFaultReport(nullptr, L"invalid CRT parameter");
    TerminateProcess(GetCurrentProcess(), 3);
}

void OnSignal(int sig) {
    if (InterlockedExchange(&g_faultWritten, 1) == 0) {
        wchar_t reason[64]{};
        _snwprintf_s(reason, 64, _TRUNCATE, L"CRT signal %d", sig);
        WriteFaultReport(nullptr, reason);
    }
    _exit(3);
}

// ------------------------------------------------------------------ zip writer (stored)
uint32_t Crc32(const uint8_t* data, size_t len) {
    static uint32_t table[256]{};
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        init = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) c = table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void AppendLe16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back(static_cast<uint8_t>(x & 0xFF));
    v.push_back(static_cast<uint8_t>((x >> 8) & 0xFF));
}
void AppendLe32(std::vector<uint8_t>& v, uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back(static_cast<uint8_t>((x >> (8 * i)) & 0xFF));
}
void AppendBytes(std::vector<uint8_t>& v, const void* p, size_t n) {
    const auto* b = static_cast<const uint8_t*>(p);
    v.insert(v.end(), b, b + n);
}

struct ZipItem {
    std::string name;
    std::vector<uint8_t> data;
};

bool ReadFileBytes(const wchar_t* path, std::vector<uint8_t>& out, size_t maxBytes = 40u * 1024u * 1024u) {
    out.clear();
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER li{};
    if (!GetFileSizeEx(f, &li) || li.QuadPart <= 0 || static_cast<uint64_t>(li.QuadPart) > maxBytes) {
        CloseHandle(f);
        return false;
    }
    out.resize(static_cast<size_t>(li.QuadPart));
    DWORD got = 0;
    const BOOL ok = ReadFile(f, out.data(), static_cast<DWORD>(out.size()), &got, nullptr);
    CloseHandle(f);
    if (!ok) out.clear();
    else out.resize(got);
    return ok && !out.empty();
}

bool WriteStoredZip(const wchar_t* zipPath, const std::vector<ZipItem>& items) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    const uint16_t dosTime = static_cast<uint16_t>((st.wHour << 11) | (st.wMinute << 5) | (st.wSecond / 2));
    const uint16_t dosDate = static_cast<uint16_t>(((st.wYear - 1980) << 9) | (st.wMonth << 5) | st.wDay);

    std::vector<uint8_t> out;
    struct Central { std::string name; uint32_t crc; uint32_t size; uint32_t offset; };
    std::vector<Central> centrals;
    for (const auto& it : items) {
        if (it.name.empty() || it.name.size() > 200 || it.data.empty()) continue;
        if (out.size() + it.data.size() + 1024 > 80u * 1024u * 1024u) continue;
        const uint32_t offset = static_cast<uint32_t>(out.size());
        const uint32_t crc = Crc32(it.data.data(), it.data.size());
        const uint32_t sz = static_cast<uint32_t>(it.data.size());
        AppendLe32(out, 0x04034b50u);
        AppendLe16(out, 20);       // version needed
        AppendLe16(out, 0x0800);   // UTF-8 names
        AppendLe16(out, 0);        // stored
        AppendLe16(out, dosTime);
        AppendLe16(out, dosDate);
        AppendLe32(out, crc);
        AppendLe32(out, sz);
        AppendLe32(out, sz);
        AppendLe16(out, static_cast<uint16_t>(it.name.size()));
        AppendLe16(out, 0);
        AppendBytes(out, it.name.data(), it.name.size());
        AppendBytes(out, it.data.data(), it.data.size());
        centrals.push_back({it.name, crc, sz, offset});
    }
    const uint32_t cdOffset = static_cast<uint32_t>(out.size());
    for (const auto& c : centrals) {
        AppendLe32(out, 0x02014b50u);
        AppendLe16(out, 20);   // made by
        AppendLe16(out, 20);   // needed
        AppendLe16(out, 0x0800);
        AppendLe16(out, 0);
        AppendLe16(out, dosTime);
        AppendLe16(out, dosDate);
        AppendLe32(out, c.crc);
        AppendLe32(out, c.size);
        AppendLe32(out, c.size);
        AppendLe16(out, static_cast<uint16_t>(c.name.size()));
        AppendLe16(out, 0);
        AppendLe16(out, 0);
        AppendLe16(out, 0);
        AppendLe16(out, 0);
        AppendLe32(out, 0);
        AppendLe32(out, c.offset);
        AppendBytes(out, c.name.data(), c.name.size());
    }
    const uint32_t cdSize = static_cast<uint32_t>(out.size()) - cdOffset;
    AppendLe32(out, 0x06054b50u);
    AppendLe16(out, 0);
    AppendLe16(out, 0);
    AppendLe16(out, static_cast<uint16_t>(centrals.size()));
    AppendLe16(out, static_cast<uint16_t>(centrals.size()));
    AppendLe32(out, cdSize);
    AppendLe32(out, cdOffset);
    AppendLe16(out, 0);

    HANDLE f = CreateFileW(zipPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(f, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
    CloseHandle(f);
    return ok && written == out.size();
}

bool CopyToClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
    bool ok = false;
    if (h) {
        if (void* p = GlobalLock(h)) {
            memcpy(p, text.c_str(), bytes);
            GlobalUnlock(h);
            if (SetClipboardData(CF_UNICODETEXT, h)) ok = true;
        }
        if (!ok) GlobalFree(h);
    }
    CloseClipboard();
    return ok;
}

std::wstring BuildSystemInfo() {
    wchar_t buf[512]{};
    std::wstring out = L"NRFW Slim Trainer diagnostic info\r\n";
    _snwprintf_s(buf, 512, _TRUNCATE, L"version: %ls\r\ncommit: %hs\r\n", kVersion, NRFW_BUILD_GIT_SHA);
    out += buf;
    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    MEMORYSTATUSEX ms{}; ms.dwLength = sizeof(ms);
    GlobalMemoryStatusEx(&ms);
    _snwprintf_s(buf, 512, _TRUNCATE,
                 L"processors: %lu  arch: %u  totalRAM_MB: %llu\r\nscreen: %ldx%ld  dpi: %u\r\n",
                 si.dwNumberOfProcessors, static_cast<unsigned>(si.wProcessorArchitecture),
                 static_cast<unsigned long long>(ms.ullTotalPhys / (1024ULL * 1024ULL)),
                 GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN),
                 static_cast<unsigned>(GetDpiForSystem()));
    out += buf;
    OSVERSIONINFOW os{};
    os.dwOSVersionInfoSize = sizeof(os);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    if (GetVersionExW(&os)) {
        _snwprintf_s(buf, 512, _TRUNCATE, L"windows: %lu.%lu build %lu\r\n",
                     os.dwMajorVersion, os.dwMinorVersion, os.dwBuildNumber);
        out += buf;
    }
#pragma GCC diagnostic pop
    return out;
}

void AppendUtf8Text(std::vector<ZipItem>& items, const std::string& name, const std::wstring& text) {
    ZipItem it{};
    it.name = name;
    const std::string utf8 = ToUtf8(text);
    // UTF-8 BOM helps Notepad open Chinese correctly.
    it.data.push_back(0xEF);
    it.data.push_back(0xBB);
    it.data.push_back(0xBF);
    it.data.insert(it.data.end(), utf8.begin(), utf8.end());
    items.push_back(std::move(it));
}

void AppendFileIfExists(std::vector<ZipItem>& items, const std::string& zipName, const std::wstring& path) {
    std::vector<uint8_t> bytes;
    if (!ReadFileBytes(path.c_str(), bytes)) return;
    ZipItem it{};
    it.name = zipName;
    it.data = std::move(bytes);
    items.push_back(std::move(it));
}

} // namespace

const wchar_t* Version() { return kVersion; }

void Log(const wchar_t* tag, const wchar_t* fmt, ...) {
    wchar_t msg[900]{};
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(msg, 900, _TRUNCATE, fmt, ap);
    va_end(ap);

    wchar_t ts[32]{};
    SYSTEMTIME st{};
    GetLocalTime(&st);
    _snwprintf_s(ts, 32, _TRUNCATE, L"%02u:%02u:%02u.%03u", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    wchar_t line[kRingLineChars]{};
    _snwprintf_s(line, kRingLineChars, _TRUNCATE, L"[%ls][T%05lu][%ls] %ls\r\n", ts,
                 GetCurrentThreadId() % 100000u, tag ? tag : L"-", msg);

    if (g_lockReady) EnterCriticalSection(&g_lock);
    // ring copy (fixed size, no heap)
    if (g_lockReady) {
        wcsncpy_s(g_ring[g_ringNext], kRingLineChars, line, _TRUNCATE);
        g_ringNext = (g_ringNext + 1) % kRingSlots;
        if (g_ringCount < kRingSlots) ++g_ringCount;
    }
    if (g_logFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(g_logFile, line, static_cast<DWORD>(wcslen(line) * sizeof(wchar_t)), &written, nullptr);
    }
    if (g_lockReady) LeaveCriticalSection(&g_lock);
}

void Init(HINSTANCE) {
    InitializeCriticalSection(&g_lock);
    g_lockReady = true;

    wchar_t local[MAX_PATH]{};
    if (SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, nullptr, SHGFP_TYPE_CURRENT, local) != S_OK ||
        !local[0]) {
        if (GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH) == 0) local[0] = 0;
    }
    if (local[0]) {
        JoinPath(g_baseDir, MAX_PATH, local, L"NRFWOpenBetaTrainer");
        EnsureDir(g_baseDir);
        JoinPath(g_logsDir, MAX_PATH, g_baseDir, L"logs");
        EnsureDir(g_logsDir);
    } else {
        wcscpy_s(g_baseDir, MAX_PATH, L".");
        wcscpy_s(g_logsDir, MAX_PATH, L".");
    }

    JoinPath(g_markerPath, MAX_PATH, g_logsDir, L"running.flag");
    JoinPath(g_pendingPath, MAX_PATH, g_logsDir, L"pending_abnormal.txt");

    // A pending abnormal-exit report persists across launches with the same
    // version; when the app version changes (new release) it resets itself.
    std::wstring resetOldVersion;
    {
        std::wstring pt;
        if (ReadWholeText(g_pendingPath, pt) && !pt.empty()) {
            PendingInfo pi;
            pi.session = GetLineValue(pt, L"session");
            pi.started = GetLineValue(pt, L"started");
            pi.logPath = GetLineValue(pt, L"log");
            pi.version = GetLineValue(pt, L"version");
            pi.commit = GetLineValue(pt, L"commit");
            pi.zipPath = GetLineValue(pt, L"zip");
            if (!pi.session.empty() && pi.version == kVersion) {
                g_pendingActive = true;
                g_pending = pi;
            } else if (!pi.session.empty()) {
                resetOldVersion = pi.version;
                DeleteFileW(g_pendingPath);
            }
        }
    }

    // Previous run marker -> a fresh abnormal exit took place just now.
    std::wstring markerText;
    if (ReadWholeText(g_markerPath, markerText) && !markerText.empty()) {
        PendingInfo pi;
        pi.session = GetLineValue(markerText, L"session");
        pi.started = GetLineValue(markerText, L"started");
        pi.version = GetLineValue(markerText, L"version");
        pi.logPath = GetLineValue(markerText, L"log");
        if (pi.session.empty()) {
            wchar_t tmp[32]{};
            FormatLocalTime(tmp, 32, true, false);
            pi.session = tmp;
        }
        if (pi.version.empty()) pi.version = kVersion;
        g_pending = pi;
        g_pendingActive = true;
        g_newAbnormal = true;
        DeleteFileW(g_markerPath);
        SavePending(g_pending);
    }

    RotateOldLogs();

    FormatLocalTime(g_sessionId, 32, true, false);
    wchar_t logName[64]{};
    _snwprintf_s(logName, 64, _TRUNCATE, L"session_%ls.log", g_sessionId);
    JoinPath(g_logPath, MAX_PATH, g_logsDir, logName);
    g_logFile = CreateFileW(g_logPath, FILE_APPEND_DATA | SYNCHRONIZE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_logFile != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER sz{};
        if (GetFileSizeEx(g_logFile, &sz) && sz.QuadPart == 0) {
            const wchar_t bom = 0xFEFF;
            DWORD written = 0;
            WriteFile(g_logFile, &bom, sizeof(bom), &written, nullptr);
        }
    }

    // Write this session's marker.
    wchar_t started[64]{};
    FormatLocalTime(started, 64, false, false);
    wchar_t marker[1024]{};
    _snwprintf_s(marker, 1024, _TRUNCATE,
                 L"session=%ls\r\nstarted=%ls\r\nlog=%ls\r\nversion=%ls\r\ncommit=%hs\r\npid=%lu\r\n",
                 g_sessionId, started, g_logPath, kVersion, NRFW_BUILD_GIT_SHA, GetCurrentProcessId());
    if (g_logFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(g_logFile, marker, static_cast<DWORD>(wcslen(marker) * sizeof(wchar_t)), &written, nullptr);
    }
    WriteTextFile(g_markerPath, marker);

    // Crash handlers: vectored handler captures the full exception context first,
    // then the SEH filter / CRT handlers act as fallback.
    PVOID vehHandle = AddVectoredExceptionHandler(1, VectoredHandler);
    SetUnhandledExceptionFilter(UnhandledFilter);
    std::set_terminate(OnTerminate);
    _set_purecall_handler(OnPureCall);
    _set_invalid_parameter_handler(OnInvalidParameter);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    signal(SIGABRT, OnSignal);
    signal(SIGFPE, OnSignal);
    signal(SIGILL, OnSignal);
    signal(SIGSEGV, OnSignal);

    g_initialized = true;
    Log(L"APP", L"===== NRFW Slim v%ls start (commit %hs, pid %lu) =====", kVersion,
        NRFW_BUILD_GIT_SHA, GetCurrentProcessId());
    if (g_newAbnormal) {
        Log(L"APP", L"previous session %ls (%ls) ended abnormally; log=%ls", g_pending.session.c_str(),
            g_pending.version.c_str(), g_pending.logPath.c_str());
    }
    if (g_pendingActive) {
        Log(L"DIAG", L"pending abnormal report kept: session=%ls version=%ls zip=%ls",
            g_pending.session.c_str(), g_pending.version.c_str(), g_pending.zipPath.c_str());
    }
    if (!resetOldVersion.empty()) {
        Log(L"DIAG", L"pending abnormal report reset: app version changed %ls -> %ls",
            resetOldVersion.c_str(), kVersion);
    }
    Log(L"APP", L"logs dir: %ls veh=%p", g_logsDir, vehHandle);
}

void Shutdown() {
    if (!g_initialized) return;
    Log(L"APP", L"===== normal exit =====");
    g_initialized = false;
    if (g_lockReady) EnterCriticalSection(&g_lock);
    if (g_logFile != INVALID_HANDLE_VALUE) {
        CloseHandle(g_logFile);
        g_logFile = INVALID_HANDLE_VALUE;
    }
    if (g_lockReady) LeaveCriticalSection(&g_lock);
    DeleteFileW(g_markerPath);
}

bool BuildRecoveryPackage(const PendingInfo& info, std::wstring& zipOut) {
    zipOut.clear();
    const std::wstring crashBase = std::wstring(L"crash_") + info.session;
    const std::wstring prevLog = !info.logPath.empty()
        ? info.logPath
        : (std::wstring(g_logsDir) + L"\\session_" + info.session + L".log");
    const std::wstring crashTxt = std::wstring(g_logsDir) + L"\\" + crashBase + L".txt";
    const std::wstring crashDmp = std::wstring(g_logsDir) + L"\\" + crashBase + L".dmp";
    const bool hasCrashTxt = GetFileAttributesW(crashTxt.c_str()) != INVALID_FILE_ATTRIBUTES;
    const bool hasCrashDmp = GetFileAttributesW(crashDmp.c_str()) != INVALID_FILE_ATTRIBUTES;

    wchar_t desktop[MAX_PATH]{};
    if (SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, SHGFP_TYPE_CURRENT, desktop) != S_OK ||
        !desktop[0]) {
        wchar_t profile[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH) > 0) {
            _snwprintf_s(desktop, MAX_PATH, _TRUNCATE, L"%ls\\Desktop", profile);
        } else {
            wcscpy_s(desktop, MAX_PATH, g_logsDir);
        }
    }
    wchar_t zipName[96]{};
    _snwprintf_s(zipName, 96, _TRUNCATE, L"NRFW_异常日志_%ls.zip", info.session.c_str());
    wchar_t zipPath[MAX_PATH]{};
    JoinPath(zipPath, MAX_PATH, desktop, zipName);

    std::vector<ZipItem> items;
    wchar_t readme[2048]{};
    _snwprintf_s(readme, 2048, _TRUNCATE,
                 L"《恶意不息》精简版修改器 — 异常退出诊断包\r\n\r\n"
                 L"检测到上一次运行未正常结束（版本 %ls，开始时间 %ls）。\r\n"
                 L"本压缩包由修改器在下次启动时自动生成，仅保存在本机，不会自动上传到任何服务器。\r\n"
                 L"如果需要反馈问题，请把整个 zip 发到社区（群聊 / 帖子 / GitHub Issue），并简单描述当时在做什么（例如：打开背包、切换地图、打怪时）。\r\n\r\n"
                 L"包内文件：\r\n"
                 L"  session_%ls.log  上一次运行的会话日志\r\n"
                 L"  crash_%ls.txt    崩溃报告（异常码、地址、调用栈、最近日志）%ls\r\n"
                 L"  crash_%ls.dmp    崩溃转储（可用同一版本程序配合调试工具分析）%ls\r\n"
                 L"  system.txt       系统信息（版本、屏幕、DPI、内存）\r\n"
                 L"  config.json      修改器设置（仅开关与窗口位置，不含任何账号或存档数据）\r\n",
                 info.version.empty() ? L"unknown" : info.version.c_str(),
                 info.started.empty() ? L"unknown" : info.started.c_str(),
                 info.session.c_str(), info.session.c_str(), hasCrashTxt ? L"（存在）" : L"（未生成）",
                 info.session.c_str(), hasCrashDmp ? L"（存在）" : L"（未生成）");
    AppendUtf8Text(items, "00_请先读我.txt", readme);
    const std::string sessLogName = "session_" + ToUtf8(info.session) + ".log";
    AppendFileIfExists(items, sessLogName, prevLog);
    if (hasCrashTxt) AppendFileIfExists(items, ToUtf8(crashBase) + ".txt", crashTxt);
    if (hasCrashDmp) AppendFileIfExists(items, ToUtf8(crashBase) + ".dmp", crashDmp);
    AppendUtf8Text(items, "system.txt", BuildSystemInfo());
    AppendFileIfExists(items, "config.json", std::wstring(g_baseDir) + L"\\slim_config.json");

    const bool ok = WriteStoredZip(zipPath, items);
    if (ok) zipOut = zipPath;
    Log(L"DIAG", L"recovery package %ls -> %ls (crashTxt=%d crashDmp=%d entries=%zu)",
        ok ? L"created" : L"failed", ok ? zipPath : L"-", hasCrashTxt ? 1 : 0, hasCrashDmp ? 1 : 0,
        items.size());
    return ok;
}

void NotifyWindowReady(HWND) {
    if (!g_initialized || !g_pendingActive) return;
    std::wstring zip;
    if (BuildRecoveryPackage(g_pending, zip)) g_pending.zipPath = zip;
    SavePending(g_pending);
}

bool HasPendingReport() {
    return g_pendingActive;
}

void OpenPendingReportAndReset(HWND owner) {
    if (!g_pendingActive) return;
    std::wstring zip = g_pending.zipPath;
    if (zip.empty() || GetFileAttributesW(zip.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::wstring built;
        if (BuildRecoveryPackage(g_pending, built)) {
            g_pending.zipPath = built;
            zip = built;
            SavePending(g_pending);
        }
    }
    const bool hasZip = !zip.empty() && GetFileAttributesW(zip.c_str()) != INVALID_FILE_ATTRIBUTES;
    const std::wstring shown = hasZip ? zip
                                      : (std::wstring(g_logsDir) + L"\\session_" + g_pending.session + L".log");
    CopyToClipboard(owner, shown);
    if (hasZip) {
        wchar_t args[MAX_PATH + 32]{};
        _snwprintf_s(args, MAX_PATH + 32, _TRUNCATE, L"/select,\"%ls\"", zip.c_str());
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args, nullptr, SW_SHOWNORMAL);
    } else {
        ShellExecuteW(nullptr, L"open", g_logsDir, nullptr, nullptr, SW_SHOWNORMAL);
    }
    Log(L"DIAG", L"pending abnormal report reset by user (target=%ls)", shown.c_str());
    DeleteFileW(g_pendingPath);
    g_pendingActive = false;
    g_pending = PendingInfo{};
}

} // namespace nrfw::slim::diag
