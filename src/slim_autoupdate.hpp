// ============================================================================
// Copyright (c) 2026 MoonKnight (Venompool888 / venompool). All Rights Reserved.
// NON-COMMERCIAL ATTRIBUTION LICENSE - 100% FREE / NOT FOR SALE.
// Slim personal build auto-updater: checks the personal fork's slim-v* GitHub
// Releases, verifies the asset SHA-256 against the running EXE, downloads and
// replaces it through a detached helper, then restarts automatically.
// ============================================================================
#pragma once

#include <windows.h>

#include <string>

namespace nrfw::slim {

enum class AutoUpdatePhase : int {
    Idle = 0,
    Checking = 1,
    Downloading = 2,
    Restarting = 3,
    Failed = 4,
};

struct AutoUpdateStatus {
    AutoUpdatePhase phase = AutoUpdatePhase::Idle;
    std::wstring message; // short status for the top strip; empty when idle
    bool isError = false;
};

// Starts the background worker; performs the initial check immediately and then
// every 30 minutes when RequestCheck() is called from the UI timer. `manifestUrl`
// is an optional user-supplied HTTPS update manifest (jsDelivr / Gitee / etc.);
// when empty or unavailable the GitHub Releases Atom feed is used as fallback.
void AutoUpdateStart(HWND ownerHwnd, const std::wstring& manifestUrl = L"");

// Called from the 100 ms UI timer; triggers a check every 30 minutes.
void AutoUpdateRequestCheck();

// Thread-safe snapshot for painting the top strip.
AutoUpdateStatus AutoUpdateGetStatus();

// Whether this instance can replace its own EXE automatically. Probes write
// access to the executable's directory once and caches the result.
bool AutoUpdateCanSelfReplace();

// True when the most recent update check or update attempt failed (network,
// release metadata, download, verification or replacement); cleared on the next
// successful check.
bool AutoUpdateLastCheckFailed();

} // namespace nrfw::slim
