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

// Call on normal shutdown: logs the exit and clears the running marker so the
// next start does not report an abnormal exit.
void Shutdown();

// Thread-safe line logger. `tag` is a short category such as L"UI" / L"ENGINE".
void Log(const wchar_t* tag, const wchar_t* fmt, ...);

// After the main window exists: if the previous run ended abnormally, packages
// the previous session's logs + crash report + system info into a ZIP on the
// Desktop, copies its path to the clipboard and prompts the user once.
void NotifyWindowReady(HWND hwnd);

} // namespace nrfw::slim::diag
