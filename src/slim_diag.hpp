// ============================================================================
// Copyright (c) 2026 MoonKnight (Venompool888 / venompool). All Rights Reserved.
// NON-COMMERCIAL ATTRIBUTION LICENSE - 100% FREE / NOT FOR SALE.
// Slim build crash diagnostics: lightweight session log, crash report / minidump,
// abnormal-exit detection and a one-click recovery ZIP on the user's desktop.
// Purely local - no network upload.
// ============================================================================
#pragma once

#include <windows.h>
#include <string>

namespace nrfw::slim::diag {

// Call first in wWinMain: sets up folders, rotates logs, installs crash handlers,
// detects a leftover run marker from a previous abnormal exit and starts this
// session's log + marker.
void Init(HINSTANCE inst);

// Version string of this slim build, e.g. L"0.4.8-slim".
const wchar_t* Version();

// Call on normal shutdown: logs the exit and clears the running marker so the
// next start does not report an abnormal exit.
void Shutdown();

// Thread-safe line logger. `tag` is a short category such as L"UI" / L"ENGINE".
void Log(const wchar_t* tag, const wchar_t* fmt, ...);

// After the main window exists: if there is a pending abnormal-exit report,
// (re)builds the recovery ZIP on the Desktop. No modal dialog is shown; the
// message strip rotates the clickable notice three times per launch instead.
void NotifyWindowReady(HWND hwnd);

// True while an abnormal-exit report is pending (persists across launches with
// the same version; automatically cleared when the app version changes).
bool HasPendingReport();

// Opens the pending recovery ZIP folder, copies its path to the clipboard and
// clears the pending state (the user has seen / taken the log package).
void OpenPendingReportAndReset(HWND owner);

} // namespace nrfw::slim::diag
